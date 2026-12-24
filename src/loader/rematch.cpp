#include "rematch.h"

#include <windows.h>

#include <MinHook.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <type_traits>

#include "addresses.h"
#include "import.h"
#include "loader_version.h"
#include "lobby.h"
#include "log.h"
#include "match_session.h"
#include "match_wins.h"
#include "menu.h"
#include "pointer.h"
#include "rematch_view.h"
#include "rematch_vote.h"

namespace bsr {
namespace {

constexpr size_t kDevices = 8;
constexpr uint32_t kDeviceButtons = 0x14;
constexpr size_t kMostPacketBytes = 64;
constexpr int kMostPackets = 64;  // read in one tick

// What only this file uses, as RVAs like in addresses.h.
constexpr uint32_t kAppPtr = 0x5F0860;
constexpr uint32_t kMatchOffset = 0x9E4;        // app: the match (players, wins, game type)
constexpr uint32_t kReplayModeOffset = 0xC14;   // app: 0 none, 1 recording, 2 playing back
constexpr uint32_t kReplayRoundsOffset = 0xC1C;  // app: recorded rounds, begin and end pointers
constexpr std::array<uint32_t, 2> kWins = {0x997A, 0xE822};  // match: rounds won, a byte each
constexpr uint32_t kBattleTick = 0x0DBC50;       // LGameMode_battle's tick, thiscall without arguments
constexpr uint32_t kRecorderPtr = 0x5F0924;      // streams the recorded rounds to spectators
constexpr uint32_t kRecorderRunning = 0x8FC;     // there: a byte
constexpr uint32_t kRecorderOuterLock = 0x1C, kRecorderInnerLock = 0x8D0;
constexpr uint32_t kRecorderStart = 0x1A6FB0;    // thiscall(recorder): ready for the first round
constexpr uint32_t kRecorderClear = 0x1A8280;    // thiscall(recorder), its two locks held: frees its rounds
constexpr uint32_t kSpriteReset = 0x0CF290;      // thiscall(sprite): back to its own textures and colours
constexpr uint32_t kReplayClear = 0x098A40;      // cdecl(): frees all recorded rounds

// LGameMode_battle
constexpr uint32_t kState = 0x20, kNextState = 0x24, kStateDelay = 0x2C;
constexpr uint32_t kGameType = 0x3C, kRound = 0x50, kWinsNeeded = 0x64;
constexpr uint32_t kDecidingRound = 0x68, kExtraRound = 0x6C, kRoundResult = 0x74;
constexpr uint32_t kBannerSprite = 0x120;  // "Round 1", "KO" and so on
enum : uint8_t { kStateLoad = 0x00, kStateDecide = 0x1B, kStateNextRound = 0x1F };
enum : uint8_t { kRoom = 0x0C, kCasual = 0x0D };  // 0x0B is ranked
constexpr uint32_t kRoleOffset = 0x14, kSpectator = 2;  // [[kNetPtr] + 4]

template <class T>
auto At(uintptr_t address) -> T& { return *AsPointer<T*>(address); }
auto Pointer(uintptr_t address) -> uintptr_t { return At<uint32_t>(address); }

// --- Steam's reliable, ordered peer-to-peer messages, on a channel of our own.
constexpr int kChannel = 72, kReliable = 2;
struct Net {
    bool(__cdecl* send)(void*, uint64_t receiver, const void*, uint32_t size, int type, int channel);
    bool(__cdecl* available)(void*, uint32_t* size, int channel);
    bool(__cdecl* read)(void*, void*, uint32_t room, uint32_t* size, uint64_t* from, int channel);
    void* iface;
};
Net g_net = {};

auto Connect() -> bool {
    static bool tried = false;
    if (tried) { return g_net.iface != nullptr; }
    HMODULE dll = GetModuleHandleW(L"steam_api.dll");
    if (dll == nullptr) { return false; }
    auto get = [&](auto& function, const char* name) {
        function = ImportedFunction<std::remove_reference_t<decltype(function)>>(dll, name);
        return function != nullptr;
    };
    int(__cdecl * user)() = nullptr;
    int(__cdecl * pipe)() = nullptr;
    void*(__cdecl * client)() = nullptr;
    void*(__cdecl * networking)(void*, int, int, const char*) = nullptr;
    if (!get(user, "SteamAPI_GetHSteamUser") || !get(pipe, "SteamAPI_GetHSteamPipe") || !get(client, "SteamClient") ||
        !get(networking, "SteamAPI_ISteamClient_GetISteamNetworking") ||
        !get(g_net.send, "SteamAPI_ISteamNetworking_SendP2PPacket") ||
        !get(g_net.available, "SteamAPI_ISteamNetworking_IsP2PPacketAvailable") ||
        !get(g_net.read, "SteamAPI_ISteamNetworking_ReadP2PPacket")) {
        Log("rematch: steam_api.dll lacks a networking function");
        tried = true;
        return false;
    }
    if (user() == 0 || pipe() == 0 || client() == nullptr) { return false; }
    tried = true;
    g_net.iface = networking(client(), user(), pipe(), "SteamNetworking005");
    if (g_net.iface == nullptr) { Log("rematch: Steam networking isn't available"); }
    return g_net.iface != nullptr;
}

struct Packet {
    uint32_t magic;  // includes the version of these messages, so other versions are ignored
    uint32_t match;  // so an answer that arrives late can't count for the next question
    RematchVote::Message message;
};
constexpr uint32_t kMagic = 0x42524D00U + uint32_t(kRematchProtocol);

// --- The question

struct Opponent {
    uint64_t id = 0;
    std::string name;
    bool decides_here = false;
};

std::optional<RematchVote> g_vote;  // while the question is up
Opponent g_opponent;
uint32_t g_match = 0;       // matches finished since the battle was loaded
bool g_restarting = false;  // agreed; waiting for the game to set up the next round
bool g_yes_selected = true;

// The player we fought against, if their mod has the same version of these messages.
auto FindOpponent() -> std::optional<Opponent> {
    const auto match = CurrentMatchSession();
    if (!match || match->Opponent() == 0) { return {}; }
    for (const LobbyPlayer& player : CurrentLobby().players) {
        if (!player.self && player.id == match->Opponent() && player.mod.rematch == kRematchProtocol) {
            return Opponent{.id = player.id, .name = player.name, .decides_here = match->self < player.id};
        }
    }
    return {};
}

auto Match() -> uintptr_t {
    uintptr_t app = Pointer(Rva(kAppPtr));
    return app != 0 ? Pointer(app + kMatchOffset) : 0;
}

// Whether the game has an online session that isn't in the middle of synchronized play.
auto SessionIdle() -> bool {
    uintptr_t net = Pointer(Rva(addr::kNetPtr));
    return net != 0 && At<uint8_t>(net + addr::kNetSession) != 0 && At<uint8_t>(net + addr::kNetExchanging) == 0;
}

auto IsSpectator() -> bool {
    uintptr_t net = Pointer(Rva(addr::kNetPtr));
    uintptr_t session = net != 0 ? Pointer(net + 4) : 0;
    return session == 0 || At<uint32_t>(session + kRoleOffset) == kSpectator;
}

auto MatchOver(uintptr_t battle, uintptr_t match) -> bool {
    uint32_t need = At<uint32_t>(battle + kWinsNeeded);
    return need != 0 && (At<uint8_t>(match + kWins[0]) >= need || At<uint8_t>(match + kWins[1]) >= need);
}

// Confirm, cancel, left and right are the game's own menu buttons, on every device.
enum : uint32_t { kConfirm = 1, kCancel = 0x80000000, kLeft = 0x8000, kRight = 0x10000 };
auto PressedButtons(bool first) -> uint32_t {
    static std::array<uint32_t, kDevices> last;
    uintptr_t devices = Pointer(Rva(addr::kInputManagerPtr));
    uint32_t pressed = 0;
    for (size_t i = 0; devices != 0 && i < last.size(); ++i) {
        uintptr_t device = Pointer(devices + 4 + (4 * i));
        uint32_t now = device != 0 ? At<uint32_t>(device + kDeviceButtons) : 0;
        if (!first) { pressed |= now & ~last[i]; }
        last[i] = now;
    }
    return pressed;
}

// Throws away what is left from an earlier session.
void DropOldPackets() {
    std::array<uint8_t, kMostPacketBytes> data;
    uint32_t size;
    uint64_t from;
    for (int i = 0; i < kMostPackets && g_net.available(g_net.iface, &size, kChannel); ++i) {
        if (!g_net.read(g_net.iface, data.data(), data.size(), &size, &from, kChannel)) { break; }
    }
}

void Receive(RematchVote& vote, uint32_t now) {
    uint32_t size = 0;
    for (int i = 0; i < kMostPackets && g_net.available(g_net.iface, &size, kChannel); ++i) {
        std::array<uint8_t, kMostPacketBytes> data;
        uint64_t from = 0;
        if (!g_net.read(g_net.iface, data.data(), data.size(), &size, &from, kChannel)) { break; }
        Packet packet;
        if (from != g_opponent.id || size != sizeof(packet)) { continue; }
        std::memcpy(&packet, data.data(), sizeof(packet));
        if (packet.magic != kMagic || packet.match != g_match) { continue; }
        vote.Receive(packet.message, now);
    }
}

void Send(RematchVote& vote) {
    for (RematchVote::Message message : vote.TakeMessages()) {
        Packet packet = {.magic = kMagic, .match = g_match, .message = message};
        if (!g_net.send(g_net.iface, g_opponent.id, &packet, sizeof(packet), kReliable, kChannel)) {
            Log("rematch: Steam didn't take message %u", unsigned(message));
        }
    }
}

void Ask(uintptr_t battle, uintptr_t match) {
    ++g_match;
    const uint32_t type = At<uint32_t>(battle + kGameType);
    auto opponent = FindOpponent();
    const bool replay = At<uint32_t>(Pointer(Rva(kAppPtr)) + kReplayModeOffset) == 2;
    const char* why_not = nullptr;
    if (type != kRoom && type != kCasual) {
        why_not = "not a room or casual match";
    } else if (IsSpectator()) {
        why_not = "watching";
    } else if (replay) {
        why_not = "a replay";
    // A spectator's game wouldn't know that the match starts over, and would go on to the results.
    } else if (const auto match_session = CurrentMatchSession(); match_session && match_session->spectators != 0) {
        why_not = "someone is watching";
    } else if (!opponent) {
        why_not = "the other player doesn't have this version of the mod";
    } else if (!Connect()) {
        why_not = "no Steam networking";
    }
    Log("rematch: match %u is over, %u-%u, game type %#x: %s", g_match, At<uint8_t>(match + kWins[0]),
        At<uint8_t>(match + kWins[1]), type, why_not != nullptr ? why_not : "asking");
    if (why_not != nullptr || !opponent) { return; }
    g_opponent = *opponent;
    g_vote.emplace(g_opponent.decides_here, GetTickCount());
    g_yes_selected = true;
    PressedButtons(true);
}

// One tick with the question up. Returns whether it is still open.
auto AskTick(RematchVote& vote) -> bool {
    const uint32_t now = GetTickCount();
    if (uint32_t pressed = PressedButtons(false); !vote.Answered()) {
        if ((pressed & (kLeft | kRight)) != 0) { g_yes_selected = (pressed & kLeft) != 0; }
        // Only a new press counts, so a button held since before then does nothing.
        if (!vote.MayAnswer(now)) { pressed = 0; }
        if ((pressed & kCancel) != 0) {
            vote.Answer(false);
        } else if ((pressed & kConfirm) != 0) {
            vote.Answer(g_yes_selected);
        }
    }
    Receive(vote, now);
    vote.Update(now);
    Send(vote);
    return vote.GetResult() == RematchVote::Result::kOpen;
}

// The game keeps every recorded round until the session ends, but has room for only 9. Starts
// over the way it does at the start of a session.
void ClearRecording() {
    uintptr_t app = Pointer(Rva(kAppPtr));
    uintptr_t recorder = Pointer(Rva(kRecorderPtr));
    if (At<uint32_t>(app + kReplayModeOffset) != 1) { return; }
    const int rounds = int(At<uint32_t>(app + kReplayRoundsOffset + 4) - At<uint32_t>(app + kReplayRoundsOffset)) / 4;
    if (recorder != 0 && At<uint8_t>(recorder + kRecorderRunning) != 0) {
        auto* outer = AsPointer<CRITICAL_SECTION*>(recorder + kRecorderOuterLock);
        auto* inner = AsPointer<CRITICAL_SECTION*>(recorder + kRecorderInnerLock);
        EnterCriticalSection(outer);
        EnterCriticalSection(inner);
        AsPointer<void(__fastcall*)(uintptr_t)>(Rva(kRecorderClear))(recorder);
        LeaveCriticalSection(inner);
        LeaveCriticalSection(outer);
        AsPointer<void(__fastcall*)(uintptr_t)>(Rva(kRecorderStart))(recorder);
    }
    AsPointer<void(__cdecl*)()>(Rva(kReplayClear))();
    Log("rematch: dropped %d recorded rounds of the last match", rounds);
}

// "Round 1" is the banner's own picture. For later rounds the game puts other textures over it and
// never takes them off, because its own matches always start with a new battle.
void ResetBanner(uintptr_t battle) {
    if (uintptr_t sprite = Pointer(battle + kBannerSprite)) {
        AsPointer<void(__fastcall*)(uintptr_t)>(Rva(kSpriteReset))(sprite);
    }
}

using BattleTickFn = int(__fastcall*)(uintptr_t battle, int edx);
BattleTickFn g_orig_battle_tick = nullptr;

auto __fastcall BattleTickHook(uintptr_t battle, int edx) -> int {
    const uint32_t state = At<uint32_t>(battle + kState);
    const uint32_t next = At<uint32_t>(battle + kNextState);
    if (state == kStateLoad) {  // a new battle; nobody can have asked about it yet
        g_match = 0;
        g_vote.reset();
        g_restarting = false;
        if (OnlineSession() && Connect()) { DropOldPackets(); }
    }
    const uintptr_t match = Match();
    if (match == 0 || !SessionIdle()) {
        if (g_vote) { Log("rematch: the session ended while asking"); }
        g_vote.reset();
        return g_orig_battle_tick(battle, edx);
    }

    // The game is about to decide between another round and the result screen.
    const bool deciding = next == kStateDecide && state != kStateDecide && At<uint32_t>(battle + kStateDelay) == 0;
    if (!g_vote && deciding && MatchOver(battle, match)) {
        const std::array<int, 2> wins = {At<uint8_t>(match + kWins[0]), At<uint8_t>(match + kWins[1])};
        int winner = wins[0] > wins[1] ? 0 : 1;
        if (wins[0] == wins[1]) { winner = -1; }
        MatchWinsCount(winner);
        Ask(battle, match);
    }
    if (g_vote) {
        if (next != kStateDecide) {
            Log("rematch: the game went on to state %#x by itself", next);
            g_vote.reset();
        } else if (AskTick(*g_vote)) {
            // The game's own way to wait before a state: the rest of its tick still runs.
            At<uint32_t>(battle + kStateDelay) = 1;
        } else {
            const bool rematch = g_vote->GetResult() == RematchVote::Result::kRematch;
            const char* outcome = g_vote->TheyRefused() ? "the other player doesn't" : "no";
            if (rematch) { outcome = "both want one"; }
            Log("rematch: %s", outcome);
            if (!rematch && g_vote->TheyRefused()) { Notify("%s left the match.", g_opponent.name.c_str()); }
            g_vote.reset();
            if (rematch) {
                // With 0-0 the game sees an unfinished match, and starts another round.
                for (uint32_t win_offset : kWins) { At<uint8_t>(match + win_offset) = 0; }
                At<uint8_t>(battle + kDecidingRound) = 0;
                At<uint32_t>(battle + kExtraRound) = 0;
                g_restarting = true;
            }
        }
    }

    const int result = g_orig_battle_tick(battle, edx);

    // The first tick of this state has just counted the round up. Nothing reads it before the next state.
    if (g_restarting && At<uint32_t>(battle + kState) == kStateNextRound) {
        g_restarting = false;
        At<uint32_t>(battle + kRound) = 0;
        At<uint8_t>(battle + kDecidingRound) = 0;
        At<uint32_t>(battle + kExtraRound) = 0;
        At<uint32_t>(battle + kRoundResult) = 0;
        ClearRecording();
        ResetBanner(battle);
        Log("rematch: starting again from round 1");
    }
    return result;
}

}  // namespace

auto RematchInit() -> bool {
    void* target = AsPointer<void*>(Rva(kBattleTick));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&BattleTickHook),
                                     reinterpret_cast<void**>(&g_orig_battle_tick));
    if (status == MH_OK) { status = MH_EnableHook(target); }
    if (status != MH_OK) { Log("rematch: hook failed: %s", MH_StatusToString(status)); }
    return status == MH_OK;
}

auto RematchVisible() -> bool { return g_vote.has_value(); }

void RematchDraw() {
    if (!g_vote) { return; }
    const uint32_t now = GetTickCount();
    const bool answered = g_vote->Answered();
    DrawRematchQuestion({.opponent = g_opponent.name,
                         .answered = answered,
                         .they_want = g_vote->TheyWant(),
                         .yes_selected = g_yes_selected,
                         .may_answer = g_vote->MayAnswer(now),
                         .ms_left = answered ? g_vote->TheirMsLeft(now) : g_vote->MsLeft(now),
                         .ms_total = RematchVote::kAnswerMs});
}

}  // namespace bsr

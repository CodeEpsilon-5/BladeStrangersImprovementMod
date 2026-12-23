#include "rematch.h"

#include <windows.h>

#include <MinHook.h>
#include <imgui.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <type_traits>

#include "addresses.h"
#include "lobby.h"
#include "log.h"
#include "match_session.h"
#include "match_wins.h"
#include "menu.h"
#include "online.h"
#include "rematch_vote.h"
#include "version.h"

namespace bsr {
namespace {

// What only this file uses, as RVAs like in addresses.h.
constexpr uint32_t kAppPtr = 0x5F0860;
constexpr uint32_t kMatchOffset = 0x9E4;        // app: the match (players, wins, game type)
constexpr uint32_t kReplayModeOffset = 0xC14;   // app: 0 none, 1 recording, 2 playing back
constexpr uint32_t kReplayRoundsOffset = 0xC1C;  // app: recorded rounds, begin and end pointers
constexpr uint32_t kWins[2] = {0x997A, 0xE822};  // match: rounds won, a byte each
constexpr uint32_t kBattleTick = 0x0DBC50;       // LGameMode_battle's tick, thiscall without arguments
constexpr uint32_t kRecorderPtr = 0x5F0924;      // streams the recorded rounds to spectators
constexpr uint32_t kRecorderStart = 0x1A6FB0;    // thiscall(recorder): ready for the first round
constexpr uint32_t kRecorderClear = 0x1A8280;    // thiscall(recorder), its two locks held: frees its rounds
constexpr uint32_t kSpriteReset = 0x0CF290;      // thiscall(sprite): back to its own textures and colours
constexpr uint32_t kReplayClear = 0x098A40;      // cdecl(): frees all recorded rounds

// LGameMode_battle
constexpr uint32_t kState = 0x20, kNextState = 0x24, kStateDelay = 0x2C;
constexpr uint32_t kGameType = 0x3C, kRound = 0x50, kWinsNeeded = 0x64;
constexpr uint32_t kDecidingRound = 0x68, kExtraRound = 0x6C, kRoundResult = 0x74;
constexpr uint32_t kBannerSprite = 0x120;  // "Round 1", "KO" and so on
enum : uint32_t { kStateLoad = 0x00, kStateDecide = 0x1B, kStateNextRound = 0x1F };
enum : uint32_t { kRoom = 0x0C, kCasual = 0x0D };  // 0x0B is ranked
constexpr uint32_t kRoleOffset = 0x14, kSpectator = 2;  // [[kNetPtr] + 4]

template <class T>
T& At(uintptr_t a) { return *reinterpret_cast<T*>(a); }
uintptr_t Pointer(uintptr_t a) { return At<uint32_t>(a); }

// --- Steam's reliable, ordered peer-to-peer messages, on a channel of our own.
constexpr int kChannel = 72, kReliable = 2;
struct Net {
    bool(__cdecl* send)(void*, uint64_t to, const void*, uint32_t size, int type, int channel);
    bool(__cdecl* available)(void*, uint32_t* size, int channel);
    bool(__cdecl* read)(void*, void*, uint32_t room, uint32_t* size, uint64_t* from, int channel);
    void* iface;
};
Net g_net = {};

bool Connect() {
    static bool tried = false;
    if (tried) return g_net.iface != nullptr;
    HMODULE dll = GetModuleHandleW(L"steam_api.dll");
    if (!dll) return false;
    auto get = [&](auto& f, const char* name) {
        f = reinterpret_cast<std::remove_reference_t<decltype(f)>>(reinterpret_cast<void*>(GetProcAddress(dll, name)));
        return f != nullptr;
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
    if (!user() || !pipe() || !client()) return false;
    tried = true;
    g_net.iface = networking(client(), user(), pipe(), "SteamNetworking005");
    if (!g_net.iface) Log("rematch: Steam networking isn't available");
    return g_net.iface != nullptr;
}

struct Packet {
    uint32_t magic;  // includes the protocol, so other versions are ignored
    uint32_t match;  // so an answer that arrives late can't count for the next question
    RematchVote::Message message;
};
constexpr uint32_t kMagic = 0x42524D00u + uint32_t(kProtocol);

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

// The player we fought against, if they have this version of the protocol.
std::optional<Opponent> FindOpponent() {
    const auto match = CurrentMatchSession();
    if (!match || !match->Opponent()) return {};
    for (const LobbyPlayer& p : CurrentLobby().players)
        if (!p.self && p.id == match->Opponent() && p.protocol == kProtocol)
            return Opponent{p.id, p.name, match->self < p.id};
    return {};
}

uintptr_t Match() {
    uintptr_t app = Pointer(Rva(kAppPtr));
    return app ? Pointer(app + kMatchOffset) : 0;
}

// Whether the game has an online session that isn't in the middle of synchronized play.
bool SessionIdle() {
    uintptr_t n = Pointer(Rva(addr::kNetPtr));
    return n && At<uint8_t>(n + 0x18) && !At<uint8_t>(n + 0x1A);
}

bool IsSpectator() {
    uintptr_t n = Pointer(Rva(addr::kNetPtr)), session = n ? Pointer(n + 4) : 0;
    return !session || At<uint32_t>(session + kRoleOffset) == kSpectator;
}

bool MatchOver(uintptr_t battle, uintptr_t match) {
    uint32_t need = At<uint32_t>(battle + kWinsNeeded);
    return need && (At<uint8_t>(match + kWins[0]) >= need || At<uint8_t>(match + kWins[1]) >= need);
}

// Confirm, cancel, left and right are the game's own menu buttons, on every device.
enum : uint32_t { kConfirm = 1, kCancel = 0x80000000, kLeft = 0x8000, kRight = 0x10000 };
uint32_t PressedButtons(bool first) {
    static uint32_t last[8];
    uintptr_t devices = Pointer(Rva(addr::kInputManagerPtr));
    uint32_t pressed = 0;
    for (int i = 0; devices && i < 8; ++i) {
        uintptr_t device = Pointer(devices + 4 + 4 * i);
        uint32_t now = device ? At<uint32_t>(device + 0x14) : 0;
        if (!first) pressed |= now & ~last[i];
        last[i] = now;
    }
    return pressed;
}

// Throws away what is left from an earlier session.
void DropOldPackets() {
    uint8_t data[64];
    uint32_t size;
    uint64_t from;
    for (int i = 0; i < 64 && g_net.available(g_net.iface, &size, kChannel); ++i)
        if (!g_net.read(g_net.iface, data, sizeof(data), &size, &from, kChannel)) break;
}

void Receive(uint32_t now) {
    uint32_t size = 0;
    for (int i = 0; i < 64 && g_net.available(g_net.iface, &size, kChannel); ++i) {
        uint8_t data[64];
        uint64_t from = 0;
        if (!g_net.read(g_net.iface, data, sizeof(data), &size, &from, kChannel)) break;
        Packet p;
        if (from != g_opponent.id || size != sizeof(p)) continue;
        std::memcpy(&p, data, sizeof(p));
        if (p.magic != kMagic || p.match != g_match) continue;
        g_vote->Receive(p.message, now);
    }
}

void Send() {
    for (RematchVote::Message m : g_vote->TakeMessages()) {
        Packet p = {kMagic, g_match, m};
        if (!g_net.send(g_net.iface, g_opponent.id, &p, sizeof(p), kReliable, kChannel))
            Log("rematch: Steam didn't take message %u", unsigned(m));
    }
}

void Ask(uintptr_t battle, uintptr_t match) {
    ++g_match;
    const uint32_t type = At<uint32_t>(battle + kGameType);
    auto opponent = FindOpponent();
    const bool replay = At<uint32_t>(Pointer(Rva(kAppPtr)) + kReplayModeOffset) == 2;
    const char* why_not = nullptr;
    if (type != kRoom && type != kCasual) why_not = "not a room or casual match";
    else if (IsSpectator()) why_not = "watching";
    else if (replay) why_not = "a replay";
    // A spectator's game wouldn't know that the match starts over, and would go on to the results.
    else if (const auto m = CurrentMatchSession(); m && m->spectators) why_not = "someone is watching";
    else if (!opponent) why_not = "the other player doesn't have this version of the mod";
    else if (!Connect()) why_not = "no Steam networking";
    Log("rematch: match %u is over, %u-%u, game type %#x: %s", g_match, At<uint8_t>(match + kWins[0]),
        At<uint8_t>(match + kWins[1]), type, why_not ? why_not : "asking");
    if (why_not) return;
    g_opponent = *opponent;
    g_vote.emplace(g_opponent.decides_here, GetTickCount());
    g_yes_selected = true;
    PressedButtons(true);
}

// One tick with the question up. Returns whether it is still open.
bool AskTick() {
    const uint32_t now = GetTickCount();
    if (uint32_t pressed = PressedButtons(false); !g_vote->Answered()) {
        if (pressed & (kLeft | kRight)) g_yes_selected = (pressed & kLeft) != 0;
        // Only a new press counts, so a button held since before then does nothing.
        if (!g_vote->MayAnswer(now)) pressed = 0;
        if (pressed & kCancel) g_vote->Answer(false);
        else if (pressed & kConfirm) g_vote->Answer(g_yes_selected);
    }
    Receive(now);
    g_vote->Update(now);
    Send();
    return g_vote->GetResult() == RematchVote::Result::kOpen;
}

// The game keeps every recorded round until the session ends, but has room for only 9. Starts
// over the way it does at the start of a session.
void ClearRecording() {
    uintptr_t app = Pointer(Rva(kAppPtr)), recorder = Pointer(Rva(kRecorderPtr));
    if (At<uint32_t>(app + kReplayModeOffset) != 1) return;
    const int rounds = int(At<uint32_t>(app + kReplayRoundsOffset + 4) - At<uint32_t>(app + kReplayRoundsOffset)) / 4;
    if (recorder && At<uint8_t>(recorder + 0x8FC)) {
        auto* outer = reinterpret_cast<CRITICAL_SECTION*>(recorder + 0x1C);
        auto* inner = reinterpret_cast<CRITICAL_SECTION*>(recorder + 0x8D0);
        EnterCriticalSection(outer);
        EnterCriticalSection(inner);
        reinterpret_cast<void(__fastcall*)(uintptr_t)>(Rva(kRecorderClear))(recorder);
        LeaveCriticalSection(inner);
        LeaveCriticalSection(outer);
        reinterpret_cast<void(__fastcall*)(uintptr_t)>(Rva(kRecorderStart))(recorder);
    }
    reinterpret_cast<void(__cdecl*)()>(Rva(kReplayClear))();
    Log("rematch: dropped %d recorded rounds of the last match", rounds);
}

// "Round 1" is the banner's own picture. For later rounds the game puts other textures over it and
// never takes them off, because its own matches always start with a new battle.
void ResetBanner(uintptr_t battle) {
    if (uintptr_t sprite = Pointer(battle + kBannerSprite))
        reinterpret_cast<void(__fastcall*)(uintptr_t)>(Rva(kSpriteReset))(sprite);
}

using BattleTickFn = int(__fastcall*)(uintptr_t battle, int edx);
BattleTickFn g_orig_battle_tick = nullptr;

int __fastcall BattleTickHook(uintptr_t battle, int edx) {
    const uint32_t state = At<uint32_t>(battle + kState), next = At<uint32_t>(battle + kNextState);
    if (state == kStateLoad) {  // a new battle; nobody can have asked about it yet
        g_match = 0;
        g_vote.reset();
        g_restarting = false;
        if (OnlineSession() && Connect()) DropOldPackets();
    }
    const uintptr_t match = Match();
    if (!match || !SessionIdle()) {
        if (g_vote) Log("rematch: the session ended while asking");
        g_vote.reset();
        return g_orig_battle_tick(battle, edx);
    }

    // The game is about to decide between another round and the result screen.
    const bool deciding = next == kStateDecide && state != kStateDecide && !At<uint32_t>(battle + kStateDelay);
    if (!g_vote && deciding && MatchOver(battle, match)) {
        const int wins[2] = {At<uint8_t>(match + kWins[0]), At<uint8_t>(match + kWins[1])};
        MatchWinsCount(wins[0] == wins[1] ? -1 : wins[0] > wins[1] ? 0 : 1);
        Ask(battle, match);
    }
    if (g_vote) {
        if (next != kStateDecide) {
            Log("rematch: the game went on to state %#x by itself", next);
            g_vote.reset();
        } else if (AskTick()) {
            // The game's own way to wait before a state: the rest of its tick still runs.
            At<uint32_t>(battle + kStateDelay) = 1;
        } else {
            const bool rematch = g_vote->GetResult() == RematchVote::Result::kRematch;
            Log("rematch: %s", rematch ? "both want one" : g_vote->TheyRefused() ? "the other player doesn't" : "no");
            if (!rematch && g_vote->TheyRefused()) Notify("%s left the match.", g_opponent.name.c_str());
            g_vote.reset();
            if (rematch) {
                // With 0-0 the game sees an unfinished match, and starts another round.
                for (uint32_t w : kWins) At<uint8_t>(match + w) = 0;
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

bool RematchInit() {
    void* target = reinterpret_cast<void*>(Rva(kBattleTick));
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(&BattleTickHook),
                                reinterpret_cast<void**>(&g_orig_battle_tick));
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) Log("rematch: hook failed: %s", MH_StatusToString(s));
    return s == MH_OK;
}

bool RematchVisible() { return g_vote.has_value(); }

void RematchDraw() {
    if (!g_vote) return;
    const ImGuiViewport* view = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({view->WorkPos.x + view->WorkSize.x / 2, view->WorkPos.y + view->WorkSize.y * 0.7f}, 0, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({20 * em, 0});
    ImGui::SetNextWindowBgAlpha(0.9f);
    ImGui::Begin("##rematch", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                           ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    auto centered = [](const char* text) {
        ImGui::SetCursorPosX(std::max(0.0f, (ImGui::GetWindowWidth() - ImGui::CalcTextSize(text).x) / 2));
        ImGui::TextUnformatted(text);
    };
    if (g_vote->Answered()) {
        centered(("Waiting for " + g_opponent.name + "...").c_str());
    } else {
        centered(g_vote->TheyWant() ? (g_opponent.name + " wants a rematch!").c_str() : "Rematch?");
        ImGui::Spacing();
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const ImVec2 size = {(ImGui::GetContentRegionAvail().x - gap) / 2, 0};
        auto choice = [&](const char* label, bool selected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(selected ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
            ImGui::Button(label, size);
            ImGui::PopStyleColor();
        };
        choice("Rematch", g_yes_selected);
        ImGui::SameLine(0, gap);
        choice("Leave", !g_yes_selected);
        ImGui::Spacing();
        centered(("Left or right, then confirm. " + std::to_string((g_vote->MsLeft(GetTickCount()) + 999) / 1000) + " s").c_str());
    }
    ImGui::End();
}

}  // namespace bsr

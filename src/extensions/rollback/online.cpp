#include "online.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <optional>
#include <type_traits>
#include <vector>

#include "addresses.h"
#include "hook.h"
#include "import.h"
#include "log.h"
#include "match_session.h"
#include "online_round.h"
#include "pointer.h"
#include "rollback_link.h"
#include "rollback_settings.h"
#include "rollback_version.h"
#include "shared_state.h"
#include "spectators.h"
#include "state.h"

namespace bsr {
namespace {

constexpr int kMostPackets = 64;      // read in one tick
constexpr uint32_t kMostPing = 10000;  // more is a mistake
constexpr size_t kTextSize = 160;
constexpr uint32_t kSentAgain = 10;     // states back: about a second old
constexpr uint32_t kNetReason = 0x08;  // session: why it waits

auto Read8(uintptr_t address) -> uint8_t { return *AsPointer<const uint8_t*>(address); }
auto Read16(uintptr_t address) -> uint16_t { return *AsPointer<const uint16_t*>(address); }
auto Read32(uintptr_t address) -> uint32_t { return *AsPointer<const uint32_t*>(address); }

// --- Steam's peer-to-peer packets, on a channel the game doesn't use.
constexpr int kChannel = 71;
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
        Log("online: steam_api.dll lacks a networking function");
        tried = true;
        return false;
    }
    if (user() == 0 || pipe() == 0 || client() == nullptr) { return false; }
    tried = true;
    g_net.iface = networking(client(), user(), pipe(), "SteamNetworking005");
    Log("online: Steam networking %s", g_net.iface != nullptr ? "ready" : "NOT available");
    return g_net.iface != nullptr;
}

// --- What the two copies tell each other.
struct State {
    uint32_t tick;  // ticks since the synchronized start
    uint32_t rng, round, objects;  // hashes
};
struct Packet {
    uint32_t magic;  // includes the protocol, so other versions are ignored
    uint32_t sent_ms, echo_ms;  // sender's clock; the last sent_ms it got from the other side
    uint32_t echo_age_ms;       // how long it held that one before answering
    uint32_t start;             // which synchronized start of this session the state is from
    State state;
};
constexpr uint32_t kMagic = 0x42535200U + uint32_t(kProtocol);
constexpr int kSendEvery = 6;  // ticks

uint32_t g_starts = 0, g_tick = 0;
std::vector<State> g_states;  // of this start, by tick / kSendEvery, the last kKept
constexpr size_t kKept = 256;
uint32_t g_their_ms = 0, g_their_at = 0;
bool g_heard = false;

// Packets of a round played with rollback: this, then GekkoNet's own data.
struct RoundHeader {
    uint32_t magic, round_id;
    uint32_t refuse;  // 1: "I play this round with the game's own netcode"
};
constexpr uint32_t kRoundMagic = 0x52535200U + uint32_t(kProtocol);
constexpr uint32_t kMaxPacket = 1200;  // the most an unreliable packet can hold
bool g_refusing = false;               // this round stays with the game's own netcode

struct Stats {
    uint32_t sent = 0, received = 0, compared = 0, rng = 0, round = 0, objects = 0, first = 0;
    uint32_t ping_min = ~0U, ping_max = 0, pings = 0;
    uint64_t ping_sum = 0;
    uint32_t waits = 0, wait_run = 0, longest_wait = 0;
    uint16_t delay_min = 0xFFFF, delay_max = 0;
} g_stats;

auto Sample() -> State {
    const SharedState state = ReadSharedState();
    return {.tick = g_tick, .rng = state.rng, .round = state.round, .objects = state.objects};
}

// What that player's mod says about rollback, if they have the same version of the protocol.
auto FindPeer(uint64_t player) -> std::optional<BsimPeer> {
    BsimPeer peer = {};
    if (player == 0 || g_core->find_peer(player, "rollback", &peer) == 0 || peer.network_version != kProtocol) {
        return {};
    }
    return peer;
}
// The player we fight against, if they have the same version of the protocol, or 0. Others in the
// lobby, watching or not, don't matter.
auto Peer() -> uint64_t {
    const auto match = CurrentMatchSession();
    const uint64_t opponent = match ? match->Opponent() : 0;
    return FindPeer(opponent) ? opponent : 0;
}

auto PeerCanRollBack() -> bool {
    const auto peer = FindPeer(Peer());
    return peer && peer->working != 0;
}

void SendRound(uint64_t peer, const RoundHeader& header, const void* data, uint32_t size) {
    std::array<uint8_t, kMaxPacket> packet;
    if (size > packet.size() - sizeof(header)) {
        static bool logged = false;
        if (!logged) { Log("online: a packet of %u bytes is too big to send", size); }
        logged = true;
        return;
    }
    std::memcpy(packet.data(), &header, sizeof(header));
    if (size != 0) { std::memcpy(packet.data() + sizeof(header), data, size); }
    g_net.send(g_net.iface, peer, packet.data(), uint32_t(sizeof(header) + size), 1, kChannel);  // 1 = without delay
}

void Receive(uint64_t peer) {
    uint32_t size = 0;
    for (int i = 0; i < kMostPackets && g_net.available(g_net.iface, &size, kChannel); ++i) {
        std::array<uint8_t, kMaxPacket> data;
        uint64_t from = 0;
        if (!g_net.read(g_net.iface, data.data(), data.size(), &size, &from, kChannel)) { break; }
        if (from != peer) { continue; }
        RoundHeader round;
        if (size >= sizeof(round) && (std::memcpy(&round, data.data(), sizeof(round)), round.magic == kRoundMagic)) {
            if (round.refuse != 0) {
                OnlineRoundRefused(round.round_id);
            } else if (g_refusing) {
                SendRound(peer, {.magic = kRoundMagic, .round_id = round.round_id, .refuse = 1}, nullptr, 0);
            } else {
                OnlineRoundPacket(round.round_id, data.data() + sizeof(round), size - uint32_t(sizeof(round)));
            }
            continue;
        }
        Packet packet;
        if (size != sizeof(packet)) { continue; }
        std::memcpy(&packet, data.data(), sizeof(packet));
        if (packet.magic != kMagic) { continue; }
        uint32_t now = GetTickCount();
        if (!g_heard) { Log("online: the other player's mod answers"); }
        g_heard = true;
        ++g_stats.received;
        g_their_ms = packet.sent_ms;
        g_their_at = now;
        if (packet.echo_ms != 0) {
            uint32_t ping = now - packet.echo_ms - packet.echo_age_ms;
            if (ping < kMostPing) {
                g_stats.ping_min = std::min(g_stats.ping_min, ping);
                g_stats.ping_max = std::max(g_stats.ping_max, ping);
                g_stats.ping_sum += ping;
                ++g_stats.pings;
            }
        }
        if (packet.start != g_starts) { continue; }
        // Ours may be from later, or not there yet; ticks we haven't reached are simply not compared.
        for (const State& ours : g_states) {
            if (ours.tick != packet.state.tick) { continue; }
            bool rng = ours.rng != packet.state.rng;
            bool round_state = ours.round != packet.state.round;
            bool objects = ours.objects != packet.state.objects;
            if ((rng || round_state || objects) && (g_stats.rng + g_stats.round + g_stats.objects) == 0) {
                g_stats.first = ours.tick;
            }
            ++g_stats.compared;
            g_stats.rng += static_cast<uint32_t>(rng);
            g_stats.round += static_cast<uint32_t>(round_state);
            g_stats.objects += static_cast<uint32_t>(objects);
        }
    }
}

void Send(uint64_t peer, uint32_t back) {
    if (g_states.empty()) { return; }
    // An older state, so the other side has most likely reached that tick.
    const State& state = g_states[g_states.size() - 1 - std::min<size_t>(back, g_states.size() - 1)];
    uint32_t now = GetTickCount();
    Packet packet = {.magic = kMagic,
                     .sent_ms = now,
                     .echo_ms = g_their_ms,
                     .echo_age_ms = g_their_ms != 0 ? now - g_their_at : 0,
                     .start = g_starts,
                     .state = state};
    if (g_net.send(g_net.iface, peer, &packet, sizeof(packet), 0, kChannel)) {
        ++g_stats.sent;  // 0 = unreliable
    }
}

void LogStats() {
    const Stats& stats = g_stats;
    if (g_tick != 0 || stats.received != 0) {
        Log("online:   %u ticks since the start, %u waits for the other player (longest %u ticks), input delay %u to %u",
            g_tick, stats.waits, stats.longest_wait, stats.delay_max != 0 ? stats.delay_min : 0, stats.delay_max);
        Log("online:   mod packets: %u sent, %u received; ping %u to %u ms, average %u", stats.sent, stats.received,
            stats.pings != 0 ? stats.ping_min : 0, stats.ping_max,
            stats.pings != 0 ? uint32_t(stats.ping_sum / stats.pings) : 0);
        const char* verdict = (stats.rng + stats.round + stats.objects) != 0 ? "DIFFERENT" : "SAME";
        if (stats.compared == 0) { verdict = "NOTHING COMPARED"; }
        Log("online:   %s: %u states compared; different: random numbers %u, round %u, objects %u (first on tick %u)",
            verdict, stats.compared, stats.rng, stats.round, stats.objects, stats.first);
    }
    g_stats = {};
}

// Logs every change of the session's flags. N+0x00..: see docs/findings.md.
void LogChanges(uintptr_t n, bool ran) {
    constexpr auto kFlags =
        std::to_array<uint8_t>({0x18, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x23, 0x24, 0x29, 0x2A, 0x2C});
    static std::array<uint8_t, kFlags.size()> last;
    static uint32_t last_mode = 0;
    static uint32_t last_round = 0;
    uint32_t mode = Read32(Rva(addr::kBattleModePtr));
    uint32_t round = mode != 0 ? Read32(uintptr_t(mode) + addr::kBattleRound) : 0;
    bool changed = mode != last_mode || round != last_round;
    std::array<char, kTextSize> text;
    int used = 0;
    for (size_t i = 0; i < kFlags.size(); ++i) {
        uint8_t now = Read8(n + kFlags[i]);
        changed |= now != last[i];
        used += snprintf(text.data() + used, text.size() - size_t(used), " %02x%s%u", kFlags[i],
                         now != last[i] ? "->" : "=", now);
        last[i] = now;
    }
    last_mode = mode;
    last_round = round;
    if (changed) {
        Log("online: flags%s | reason %u | battle %d round %u | tick %u since start, frame %u, delay %u, ran %d",
            text.data(), Read32(n + kNetReason), static_cast<int>(mode != 0), round, g_tick,
            Read32(n + addr::kNetFrame), Read16(n + addr::kNetDelay), static_cast<int>(ran));
    }
}

// The synchronized start is on the same tick for both players, and so is the switch: it depends
// only on the state of the match. The state before this one waits until the game's own netcode has
// counted some frames, so it has to run until then.
constexpr uint32_t kFirstRollbackState = 9;  // the start of the round's intro
bool g_round_tried = false;                  // once per synchronized start

auto BattleState() -> uint32_t {
    uint32_t mode = Read32(Rva(addr::kBattleModePtr));
    return mode != 0 ? Read32(mode + addr::kBattleState) : 0;
}

// Why this round can't be played with rollback, or nullptr.
auto WhyNot(uintptr_t n, int player) -> const char* {
    const uintptr_t common = Read32(n);
    if (!g_rollback_settings.enabled) { return "rollback is switched off in the settings"; }
    if (player != 0 && player != 1) { return "we aren't one of the fighters"; }
    if (Peer() == 0) { return "the other player doesn't have a rollback that works with ours"; }
    if (!PeerCanRollBack()) { return "rollback couldn't start on the other player's PC"; }
    if (!Connect()) { return "no Steam networking"; }
    if (Read8(n + addr::kNetEnding) != 0 || Read8(n + addr::kNetDelayChange) != 0 ||
        Read32(common + addr::kNetRequest) != 0) {
        return "the game's netcode is busy";
    }
    return nullptr;
}

void TryRound(uintptr_t n) {
    if (Read8(n + addr::kNetEnding) != 0 || BattleState() < kFirstRollbackState) { return; }
    g_round_tried = true;
    const int player = uint8_t(AsPointer<uint32_t(__fastcall*)(uintptr_t)>(Rva(addr::kNetLocalPlayer))(Read32(n + 4)));
    const uint32_t start_id = RoundId(ReadSharedState(), g_tick);
    const char* why = WhyNot(n, player);
    Log("online: round %08x: %s (tick %u, match state %#x, we are player %d, session state %u)", start_id,
        why != nullptr ? why : "switching to rollback", g_tick, BattleState(), player + 1,
        Read32(Read32(n) + addr::kNetState));
    if (const auto match = CurrentMatchSession()) {
        Log("online:   P1 %s, P2 %s, %d watching, %u in the lobby", match->fighters[0] != 0 ? "known" : "NOT KNOWN",
            match->fighters[1] != 0 ? "known" : "NOT KNOWN", match->spectators, g_core->lobby_size());
    }
    if (why == nullptr) { OnlineRoundStart({.peer = Peer(), .local_player = player, .round_id = start_id}); }
    g_refusing = !OnlineRoundRunning();
}

using SessionTickFn = uint8_t(__cdecl*)();
SessionTickFn g_orig_session_tick = nullptr;
// Runs at the start of every tick. Returns whether the game may play this tick.
auto __cdecl SessionTickHook() -> uint8_t {
    const uintptr_t net = Read32(Rva(addr::kNetPtr));  // the caller has checked that it exists
    if (OnlineRoundRunning()) {
        bool may = OnlineRoundMayTick();
        *AsPointer<uint8_t*>(net + addr::kNetWaited) = static_cast<uint8_t>(!may);
        return static_cast<uint8_t>(may);
    }
    OnlineRoundIdle();
    OnlineRoundBeforeNativeTick();
    bool was_started = Read8(net + addr::kNetStarted) != 0;
    uint8_t run = g_orig_session_tick();
    bool session = Read8(net + addr::kNetSession) != 0;
    bool started = session && Read8(net + addr::kNetStarted) != 0;
    if (session && started && !was_started) {
        ++g_starts;
        g_tick = 0;
        g_refusing = g_round_tried = false;
        g_states.clear();
        g_stats = {};
        Log("online: synchronized start %u, session object at %#x (%s saves), %u players in the lobby", g_starts,
            unsigned(net), InSavedMemory(net) ? "in" : "not in", g_core->lobby_size());
    }
    LogChanges(net, run != 0);
    SpectatorsWatch();
    if (!started) {
        if (was_started) {
            Log("online: end of start %u", g_starts);
            LogStats();
            g_tick = 0;
        }
        if (!session) { g_starts = 0; g_heard = false; g_their_ms = 0; }
        return run;
    }
    uint16_t delay = Read16(net + addr::kNetDelay);
    g_stats.delay_min = std::min(g_stats.delay_min, delay);
    g_stats.delay_max = std::max(g_stats.delay_max, delay);
    if (run != 0) {
        g_stats.wait_run = 0;
        if (g_tick % kSendEvery == 0) {
            if (g_states.size() == kKept) { g_states.erase(g_states.begin()); }
            g_states.push_back(Sample());
        }
        ++g_tick;
    } else {
        ++g_stats.waits;
        g_stats.longest_wait = std::max(g_stats.longest_wait, ++g_stats.wait_run);
    }
    uint64_t peer = Peer();
    if (peer != 0 && Connect()) {
        Receive(peer);
        static int turn = 0;
        if (++turn % kSendEvery == 0) { Send(peer, kSentAgain); }
    }
    if (run != 0 && !g_round_tried) {
        TryRound(net);  // takes effect on the next tick
    }
    return run;
}

}  // namespace

auto OnlineInit() -> bool { return HookGame(addr::kSessionTick, &SessionTickHook, &g_orig_session_tick, "online"); }

void SendToPeer(uint64_t peer, uint32_t round_id, const void* data, uint32_t size) {
    SendRound(peer, {.magic = kRoundMagic, .round_id = round_id, .refuse = 0}, data, size);
}

void ReceiveFromPeer(uint64_t peer) { Receive(peer); }

}  // namespace bsr

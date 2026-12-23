#include "online.h"

#include <windows.h>

#include <MinHook.h>

#include <atomic>
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <type_traits>
#include <vector>

#include "addresses.h"
#include "lobby.h"
#include "log.h"
#include "match_session.h"
#include "online_round.h"
#include "pointer.h"
#include "settings.h"
#include "shared_state.h"
#include "spectators.h"
#include "state.h"
#include "version.h"

namespace bsr {
namespace {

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
    if (tried) return g_net.iface != nullptr;
    HMODULE dll = GetModuleHandleW(L"steam_api.dll");
    if (!dll) return false;
    auto get = [&](auto& function, const char* name) {
        function = reinterpret_cast<std::remove_reference_t<decltype(function)>>(
            reinterpret_cast<void*>(GetProcAddress(dll, name)));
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
    if (!user() || !pipe() || !client()) return false;
    tried = true;
    g_net.iface = networking(client(), user(), pipe(), "SteamNetworking005");
    Log("online: Steam networking %s", g_net.iface ? "ready" : "NOT available");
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
constexpr uint32_t kMagic = 0x42535200u + uint32_t(kProtocol);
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
constexpr uint32_t kRoundMagic = 0x52535200u + uint32_t(kProtocol);
constexpr uint32_t kMaxPacket = 1200;  // the most an unreliable packet can hold
std::atomic<RollbackStart> g_start = RollbackStart::kNotYet;
bool g_refusing = false;               // this round stays with the game's own netcode

struct Stats {
    uint32_t sent = 0, received = 0, compared = 0, rng = 0, round = 0, objects = 0, first = 0;
    uint32_t ping_min = ~0u, ping_max = 0, pings = 0;
    uint64_t ping_sum = 0;
    uint32_t waits = 0, wait_run = 0, longest_wait = 0;
    uint16_t delay_min = 0xFFFF, delay_max = 0;
} g_stats;

auto Sample() -> State {
    const SharedState state = ReadSharedState();
    return {g_tick, state.rng, state.round, state.objects};
}

// The player we fight against, if they have the same version of the protocol, or 0. Others in the
// lobby, watching or not, don't matter.
auto Peer() -> uint64_t {
    const auto match = CurrentMatchSession();
    const uint64_t opponent = match ? match->Opponent() : 0;
    for (auto& player : CurrentLobby().players)
        if (opponent && !player.self && player.id == opponent && player.protocol == kProtocol) return opponent;
    return 0;
}

auto PeerCanRollBack() -> bool {
    const uint64_t peer = Peer();
    for (auto& player : CurrentLobby().players)
        if (player.id == peer) return player.rollback;
    return false;
}

void SendRound(uint64_t peer, const RoundHeader& header, const void* data, uint32_t size) {
    uint8_t packet[kMaxPacket];
    if (size > sizeof(packet) - sizeof(header)) {
        static bool logged = false;
        if (!logged) Log("online: a packet of %u bytes is too big to send", size);
        logged = true;
        return;
    }
    std::memcpy(packet, &header, sizeof(header));
    if (size) std::memcpy(packet + sizeof(header), data, size);
    g_net.send(g_net.iface, peer, packet, uint32_t(sizeof(header) + size), 1, kChannel);  // 1 = without delay
}

void Receive(uint64_t peer) {
    uint32_t size = 0;
    for (int i = 0; i < 64 && g_net.available(g_net.iface, &size, kChannel); ++i) {
        uint8_t data[kMaxPacket];
        uint64_t from = 0;
        if (!g_net.read(g_net.iface, data, sizeof(data), &size, &from, kChannel)) break;
        if (from != peer) continue;
        RoundHeader round;
        if (size >= sizeof(round) && (std::memcpy(&round, data, sizeof(round)), round.magic == kRoundMagic)) {
            if (round.refuse) OnlineRoundRefused(round.round_id);
            else if (g_refusing) SendRound(peer, {kRoundMagic, round.round_id, 1}, nullptr, 0);
            else OnlineRoundPacket(round.round_id, data + sizeof(round), size - uint32_t(sizeof(round)));
            continue;
        }
        Packet packet;
        if (size != sizeof(packet)) continue;
        std::memcpy(&packet, data, sizeof(packet));
        if (packet.magic != kMagic) continue;
        uint32_t now = GetTickCount();
        if (!g_heard) Log("online: the other player's mod answers");
        g_heard = true;
        ++g_stats.received;
        g_their_ms = packet.sent_ms;
        g_their_at = now;
        if (packet.echo_ms) {
            uint32_t ping = now - packet.echo_ms - packet.echo_age_ms;
            if (ping < 10000) {
                g_stats.ping_min = std::min(g_stats.ping_min, ping);
                g_stats.ping_max = std::max(g_stats.ping_max, ping);
                g_stats.ping_sum += ping;
                ++g_stats.pings;
            }
        }
        if (packet.start != g_starts) continue;
        // Ours may be from later, or not there yet; ticks we haven't reached are simply not compared.
        for (const State& ours : g_states) {
            if (ours.tick != packet.state.tick) continue;
            bool rng = ours.rng != packet.state.rng, round = ours.round != packet.state.round,
                 objects = ours.objects != packet.state.objects;
            if ((rng || round || objects) && !(g_stats.rng + g_stats.round + g_stats.objects))
                g_stats.first = ours.tick;
            ++g_stats.compared;
            g_stats.rng += rng;
            g_stats.round += round;
            g_stats.objects += objects;
        }
    }
}

void Send(uint64_t peer, uint32_t back) {
    if (g_states.empty()) return;
    // An older state, so the other side has most likely reached that tick.
    const State& state = g_states[g_states.size() - 1 - std::min<size_t>(back, g_states.size() - 1)];
    uint32_t now = GetTickCount();
    Packet packet = {kMagic, now, g_their_ms, g_their_ms ? now - g_their_at : 0, g_starts, state};
    if (g_net.send(g_net.iface, peer, &packet, sizeof(packet), 0, kChannel)) ++g_stats.sent;  // 0 = unreliable
}

void LogStats() {
    const Stats& stats = g_stats;
    if (g_tick || stats.received) {
        Log("online:   %u ticks since the start, %u waits for the other player (longest %u ticks), input delay %u to %u", g_tick,
            stats.waits, stats.longest_wait, stats.delay_max ? stats.delay_min : 0, stats.delay_max);
        Log("online:   mod packets: %u sent, %u received; ping %u to %u ms, average %u", stats.sent, stats.received,
            stats.pings ? stats.ping_min : 0, stats.ping_max, stats.pings ? uint32_t(stats.ping_sum / stats.pings) : 0);
        Log("online:   %s: %u states compared; different: random numbers %u, round %u, objects %u (first on tick %u)",
            !stats.compared                           ? "NOTHING COMPARED"
            : stats.rng + stats.round + stats.objects ? "DIFFERENT"
                                                      : "SAME",
            stats.compared, stats.rng, stats.round, stats.objects, stats.first);
    }
    g_stats = {};
}

// Logs every change of the session's flags. N+0x00..: see docs/findings.md.
void LogChanges(uintptr_t n, bool ran) {
    constexpr uint8_t kFlags[] = {0x18, 0x1A, 0x1B, 0x1C, 0x1D, 0x1E, 0x1F, 0x23, 0x24, 0x29, 0x2A, 0x2C};
    static uint8_t last[std::size(kFlags)];
    static uint32_t last_mode = 0, last_round = 0;
    uint32_t mode = Read32(Rva(addr::kBattleModePtr));
    uint32_t round = mode ? Read32(uintptr_t(mode) + addr::kBattleRound) : 0;
    bool changed = mode != last_mode || round != last_round;
    char text[160];
    int used = 0;
    for (size_t i = 0; i < std::size(kFlags); ++i) {
        uint8_t now = Read8(n + kFlags[i]);
        changed |= now != last[i];
        used += snprintf(text + used, sizeof(text) - size_t(used), " %02x%s%u", kFlags[i], now != last[i] ? "->" : "=", now);
        last[i] = now;
    }
    last_mode = mode;
    last_round = round;
    if (changed)
        Log("online: flags%s | reason %u | battle %d round %u | tick %u since start, frame %u, delay %u, ran %d", text,
            Read32(n + 8), mode != 0, round, g_tick, Read32(n + addr::kNetFrame), Read16(n + addr::kNetDelay), ran);
}

// The synchronized start is on the same tick for both players, and so is the switch: it depends
// only on the state of the match. The state before this one waits until the game's own netcode has
// counted some frames, so it has to run until then.
constexpr uint32_t kFirstRollbackState = 9;  // the start of the round's intro
bool g_round_tried = false;                  // once per synchronized start

auto BattleState() -> uint32_t {
    uint32_t mode = Read32(Rva(addr::kBattleModePtr));
    return mode ? Read32(mode + addr::kBattleState) : 0;
}

// Why this round can't be played with rollback, or nullptr.
auto WhyNot(uintptr_t n, int player) -> const char* {
    const uintptr_t common = Read32(n);
    if (!g_settings.rollback_enabled) return "rollback is switched off in the settings";
    if (player != 0 && player != 1) return "we aren't one of the fighters";
    if (!Peer()) return "the other player doesn't have this version of the mod";
    if (!PeerCanRollBack()) return "rollback couldn't start on the other player's PC";
    if (!Connect()) return "no Steam networking";
    if (Read8(n + addr::kNetEnding) || Read8(n + addr::kNetDelayChange) || Read32(common + addr::kNetRequest))
        return "the game's netcode is busy";
    return nullptr;
}

void TryRound(uintptr_t n) {
    if (Read8(n + addr::kNetEnding) || BattleState() < kFirstRollbackState) return;
    g_round_tried = true;
    int player = int(AsPointer<uint32_t(__fastcall*)(uintptr_t)>(Rva(addr::kNetLocalPlayer))(Read32(n + 4)) & 0xFF);
    const uint32_t start_id = RoundId(ReadSharedState(), g_tick);
    const char* why = WhyNot(n, player);
    Log("online: round %08x: %s (tick %u, match state %#x, we are player %d, session state %u)", start_id,
        why ? why : "switching to rollback", g_tick, BattleState(), player + 1, Read32(Read32(n) + addr::kNetState));
    if (const auto match = CurrentMatchSession())
        Log("online:   P1 %s, P2 %s, %d watching, %u in the lobby", match->fighters[0] ? "known" : "NOT KNOWN",
            match->fighters[1] ? "known" : "NOT KNOWN", match->spectators, unsigned(CurrentLobby().players.size()));
    if (!why) OnlineRoundStart({Peer(), player, start_id});
    g_refusing = !OnlineRoundRunning();
}

using SessionTickFn = uint8_t(__cdecl*)();
SessionTickFn g_orig_session_tick = nullptr;
// Runs at the start of every tick. Returns whether the game may play this tick.
auto __cdecl SessionTickHook() -> uint8_t {
    const uintptr_t net = Read32(Rva(addr::kNetPtr));  // the caller has checked that it exists
    if (OnlineRoundRunning()) {
        bool may = OnlineRoundMayTick();
        *AsPointer<uint8_t*>(net + addr::kNetWaited) = !may;
        return may;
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
            unsigned(net), InSavedMemory(net) ? "in" : "not in", unsigned(CurrentLobby().players.size()));
    }
    LogChanges(net, run);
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
    if (run) {
        g_stats.wait_run = 0;
        if (g_tick % kSendEvery == 0) {
            if (g_states.size() == kKept) g_states.erase(g_states.begin());
            g_states.push_back(Sample());
        }
        ++g_tick;
    } else {
        ++g_stats.waits;
        g_stats.longest_wait = std::max(g_stats.longest_wait, ++g_stats.wait_run);
    }
    uint64_t peer = Peer();
    if (peer && Connect()) {
        Receive(peer);
        static int turn = 0;
        if (++turn % kSendEvery == 0) Send(peer, 10);  // about a second old
    }
    if (run && !g_round_tried) TryRound(net);  // takes effect on the next tick
    return run;
}

}  // namespace

void SetRollbackStart(RollbackStart start) { g_start = start; }
auto CurrentRollbackStart() -> RollbackStart { return g_start; }

auto OnlineInit() -> bool {
    void* target = AsPointer<void*>(Rva(addr::kSessionTick));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&SessionTickHook),
                                     reinterpret_cast<void**>(&g_orig_session_tick));
    if (status == MH_OK) status = MH_EnableHook(target);
    if (status != MH_OK) Log("online: hook failed: %s", MH_StatusToString(status));
    return status == MH_OK;
}

void SendToPeer(uint64_t peer, uint32_t round_id, const void* data, uint32_t size) {
    SendRound(peer, {kRoundMagic, round_id, 0}, data, size);
}

void ReceiveFromPeer(uint64_t peer) { Receive(peer); }

auto OnlineSession() -> bool {
    uint32_t net = Read32(Rva(addr::kNetPtr));
    return net && Read8(net + addr::kNetSession);
}

}  // namespace bsr

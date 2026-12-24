#include "online_round.h"

#include <windows.h>

#include <gekkonet.h>

#include <algorithm>
#include <array>
#include <cstdlib>
#include <cstring>
#include <vector>

#include "addresses.h"
#include "buttons.h"
#include "inputs.h"
#include "log.h"
#include "network_memory.h"
#include "pointer.h"
#include "rollback_settings.h"
#include "shared_state.h"
#include "sounds.h"
#include "spectators.h"
#include "state.h"
#include "textures.h"
#include "units.h"

namespace bsr {
namespace {

constexpr size_t kRecentTicks = 60;
constexpr size_t kRawWords = 13;            // of a device's own input state
constexpr size_t kUsualPercent = 99;        // slower ticks than this are the exceptions
constexpr int kMostDesyncs = 10;       // in the log
constexpr int kSlowEvery = 15;         // ticks: at most one of these may take longer
constexpr float kTooFarAhead = 0.9F;        // ticks
constexpr size_t kMostIncoming = 256;       // packets
// Flags of the session that mean the game is ending it.
constexpr std::array<uint32_t, 4> kBrokenFlags = {0x1F, 0x25, 0x26, 0x27};

// Both sides must use the same values: they decide on which tick a round ends.
constexpr int kWindow = RollbackSettings::kMaxRollback;  // ticks we may run without the other side's input
constexpr int kFinal = kWindow + 3;              // a tick this old can't change any more
constexpr int kNoInputAfter = 2 * kFinal;        // after the tick that ended the round: only empty inputs
constexpr int kLastTick = kNoInputAfter + kWindow + 5;
static_assert(kNoInputAfter > kFinal + RollbackSettings::kMaxInputDelay);

// A save costs about as much as a tick, and most are never needed. So only every few ticks get
// one; going back to a tick without one means starting from the save before it.
constexpr int kSaveEvery = 3;
constexpr int kSaveAtLeastEvery = 6;  // even if that means waiting for the network thread
constexpr int kOldestLoad = kWindow + 3;  // GekkoNet never goes back further than this
constexpr double kConnectMs = 5000, kLingerMs = 3000;
constexpr unsigned kTimeoutMs = 5000;  // without packets, in a round

using NetInput = uint32_t;  // the game's own 15 button bits

struct Frame {
    int number = -1;
    std::array<NetInput, 2> input = {};
    TickInputs rest;  // the state of the input devices, for replays
    bool ended = false;  // the game has asked to end the round
    RecordedInputs recorded;  // by the end of this tick
};
constexpr int kFrames = 64;
std::array<Frame, kFrames> g_frames;
auto At(int n) -> Frame& { return g_frames[unsigned(n) % kFrames]; }

enum class Phase : uint8_t { kOff, kConnecting, kPlaying };
Phase g_phase = Phase::kOff;
bool g_may_tick = false;
OnlineRoundSetup g_setup;
GekkoSession* g_session = nullptr;
double g_since = 0;          // start of the connecting or lingering phase
double g_linger_until = 0;   // after the round
std::vector<int> g_saved;    // the frame of every save we hold, newest last
int g_next = 0;              // the next frame to play for the first time
int g_end_frame = -1;        // the round ended on this one, for certain
int g_delay = 0;
bool g_refused = false;
bool g_cut_off = false;  // the round stopped halfway, so the game's own netcode can't carry on

// Where the time of one tick went, in ms.
struct Cost {
    int frame = 0, replayed = 0, saves = 0;
    double total = 0, load = 0, save = 0, wait = 0, ticks = 0, network = 0;
    size_t written = 0;  // pages written since the last save, at the newest save or load
    double ask = 0;      // part of the load: asking the system which pages were written
    LoadParts load_parts;
};
Cost g_cost;
constexpr size_t kSlowest = 4;

// How many ticks each of the last 60 updates took back.
std::array<int, kRecentTicks> g_recent = {};
unsigned g_recent_at = 0;

struct Stats {
    std::vector<Cost> slowest;
    int skipped_saves = 0;
    int updates = 0, waits = 0, slowed = 0, replayed = 0, rollbacks = 0, longest = 0, desyncs = 0, since_slowed = 0;
    int saves = 0;
    std::vector<double> ms, rollback_ms;  // per tick; only the ticks with a rollback
} g_stats;

auto Read32(uintptr_t address) -> uint32_t { return *AsPointer<const uint32_t*>(address); }
auto NetObject() -> uintptr_t { return Read32(Rva(addr::kNetPtr)); }

// For the log: what the match is doing, as of the newest tick.
void LogMatchState() {
    static uint32_t last = 0;
    uintptr_t mode = Read32(Rva(addr::kBattleModePtr));
    uint32_t state = mode != 0 ? Read32(mode + addr::kBattleState) : 0;
    if (state == last) { return; }
    last = state;
    Log("round: match state %#x on tick %d, request %#x", state, g_next - 1, Read32(Read32(NetObject()) + addr::kNetRequest));
}

struct Incoming {
    std::vector<uint8_t> data;
};
std::vector<Incoming> g_incoming;
std::vector<GekkoNetResult*> g_results;

void SendData(GekkoNetAddress* /*unused*/, const char* data, int size) {
    SendToPeer(g_setup.peer, g_setup.round_id, data, uint32_t(size));
}
auto Copy(const void* from, size_t size) -> void* {
    void* copy = std::malloc(size);
    std::memcpy(copy, from, size);
    return copy;
}
auto ReceiveData(int* count) -> GekkoNetResult** {
    ReceiveFromPeer(g_setup.peer);
    g_results.clear();
    for (auto& packet : g_incoming) {
        auto* result = static_cast<GekkoNetResult*>(std::malloc(sizeof(GekkoNetResult)));
        result->addr.data = Copy(&g_setup.peer, sizeof(g_setup.peer));
        result->addr.size = sizeof(g_setup.peer);
        result->data = Copy(packet.data.data(), packet.data.size());
        result->data_len = unsigned(packet.data.size());
        g_results.push_back(result);
    }
    g_incoming.clear();
    *count = int(g_results.size());
    return g_results.data();
}
void FreeData(void* data) { std::free(data); }
GekkoNetAdapter g_adapter = {&SendData, &ReceiveData, &FreeData};

// timeGetTime as the game calls it: it is in winmm.dll, and that's us.
auto GameTime() -> uint32_t { return AsPointer<DWORD(WINAPI*)()>(uintptr_t(Read32(Rva(addr::kIatTimeGetTime))))(); }

auto EndRequested() -> bool {
    uintptr_t common = Read32(NetObject());  // NetComData2
    return common != 0 && Read32(common + addr::kNetRequest) != 0;
}

auto ButtonTable() -> const uint32_t* { return AsPointer<const uint32_t*>(Rva(addr::kNetButtonTable)); }
constexpr int kNetButtons = 15;

// What 0x5974B0 does: the local player's own device and key settings, packed into 15 bits.
auto ReadLocalInput() -> NetInput {
    uintptr_t app = Read32(Rva(addr::kGameAppPtr));
    uintptr_t battle = app != 0 ? Read32(app + addr::kAppBattle) : 0;
    uintptr_t manager = Read32(Rva(addr::kInputManagerPtr));
    if (battle == 0 || manager == 0 || Read32(app + addr::kAppMenusOpen) != 0) { return 0; }
    uintptr_t player = battle + (addr::kBattlePlayerSize * uint32_t(g_setup.local_player));
    uintptr_t device = Read32(manager + addr::kInputPlayersOffset + (4 * Read32(player + addr::kBattlePlayerDevice)));
    if (device == 0) { return 0; }
    Buttons buttons = ReadLiveButtons(device, player + addr::kBattlePlayerKeys);
    uint32_t held = buttons.held | buttons.pressed;  // a tap shorter than a tick still counts
    NetInput input = 0;
    for (int i = 0; i < kNetButtons; ++i) {
        if ((held & ButtonTable()[i]) == ButtonTable()[i]) { input |= 1U << i; }
    }
    return input;
}

// What 0x596CC0 does: gives a player's input for one tick to the device the fighter reads.
void ApplyInput(size_t player, NetInput input) {
    uintptr_t device = NetObject() + addr::kNetDevices + (addr::kNetDeviceSize * uint32_t(player));
    std::array<uint32_t, kRawWords> raw = {};
    for (int i = 0; i < kNetButtons; ++i) {
        if ((input >> i & 1) != 0) { raw[0] |= ButtonTable()[i]; }
    }
    std::memcpy(AsPointer<void*>(device + addr::kNetDeviceRaw), raw.data(), sizeof(raw));
    AsPointer<void(__fastcall*)(uintptr_t, void*)>(Rva(addr::kUpdateDevice))(device, nullptr);
    *AsPointer<uint32_t*>(device + addr::kNetDeviceQueued) = 0;
}

void RunTick(int number, bool replay, const std::function<void()>& tick) {
    Frame& frame = At(number);
    for (size_t player = 0; player < frame.input.size(); ++player) { ApplyInput(player, frame.input[player]); }
    InputsForce({}, frame.rest, replay);
    double start = NowMs();
    tick();
    g_cost.ticks += NowMs() - start;
    InputsLive();
    frame.ended = EndRequested();
    frame.recorded = RecordedSoFar();
}

void Advance(const GekkoGameEvent& event, const std::function<void()>& tick) {
    const auto& adv = event.data.adv;
    Frame& frame = At(adv.frame);
    frame.number = adv.frame;
    std::memcpy(frame.input.data(), adv.inputs, sizeof(frame.input));
    RunTick(adv.frame, adv.rolling_back, tick);
    if (!adv.rolling_back) { g_next = adv.frame + 1; }
}

void SaveIfDue(int frame) {
    const int since = g_saved.empty() ? kSaveAtLeastEvery : frame - g_saved.back();
    if (since < kSaveEvery) { return; }
    g_saved.push_back(frame);
    size_t old = 0;
    while (old + 1 < g_saved.size() && g_saved[old + 1] <= frame - kOldestLoad) { ++old; }
    double start = NowMs();
    if (since >= kSaveAtLeastEvery) {
        SaveState(g_saved.size() - old);
    } else if (!TrySaveState(g_saved.size() - old)) {
        g_saved.pop_back();
        ++g_stats.skipped_saves;
        return;
    }
    g_saved.erase(g_saved.begin(), g_saved.begin() + long(old));
    g_cost.save += NowMs() - start;
    g_cost.wait += LastNetworkWaitMs();
    g_cost.written = LastDirtyStats().written;
    ++g_cost.saves;
    ++g_stats.saves;
}

// Goes back to the end of tick `frame`. Returns how many ticks had to be replayed for that, or
// -1 if it isn't possible. Those ticks already had the right inputs.
auto GoBackTo(int frame, const std::function<void()>& tick) -> int {
    auto saved = std::ranges::upper_bound(g_saved, frame);
    double start = NowMs();
    if (saved == g_saved.begin() || !LoadState(size_t(g_saved.end() - saved))) { return -1; }
    g_cost.load += NowMs() - start;
    g_cost.wait += LastNetworkWaitMs();
    g_cost.written = LastDirtyStats().written;
    g_cost.ask = LastDirtyStats().ask_ms;
    g_cost.load_parts = LastLoadParts();
    g_saved.erase(saved, g_saved.end());
    for (int number = g_saved.back() + 1; number <= frame; ++number) {
        if (At(number).number != number) { return -1; }
        RunTick(number, true, tick);
    }
    return frame - g_saved.back();
}

void LogRound(const char* why) {
    Log("round: %s after %d ticks (id %08x)", why, g_next, g_setup.round_id);
    if (g_next == 0) { return; }
    auto log_times = [](const char* what, std::vector<double>& times) {
        if (times.empty()) { return; }
        std::ranges::sort(times);
        double sum = 0;
        for (double time : times) { sum += time; }
        Log("round:   time per %s: average %.2f ms, median %.2f, 99%% under %.2f, worst %.2f", what,
            sum / double(times.size()), times[times.size() / 2], times[times.size() * kUsualPercent / kPercent],
            times.back());
    };
    log_times("tick", g_stats.ms);
    log_times("tick with a rollback", g_stats.rollback_ms);
    for (const Cost& cost : g_stats.slowest) {
        Log("round:   slow: tick %d took %.2f ms: %.2f for the game's %d ticks, %.2f loading, %.2f for %d saves (%.2f of both "
            "waiting for the network thread), %.2f for GekkoNet, %zu pages written", cost.frame, cost.total, cost.ticks, cost.replayed + 1, cost.load, cost.save,
            cost.saves, cost.wait, cost.network, cost.written);
        const LoadParts& parts = cost.load_parts;
        if (cost.load > 0) {
            Log("round:     loading: %.2f sounds, %.2f asking which pages were written, %.2f finding what changed, "
                "%.2f checking %d locks, %.2f writing (%.2f memory, %.2f sound counts), %.2f textures", parts.sounds, cost.ask, parts.find - cost.ask,
                parts.locks, parts.locks_checked, parts.write - parts.locks, parts.pages, parts.sound_counts,
                parts.graphics);
        }
    }
    if (g_stats.skipped_saves != 0) {
        Log("round:   %d saves put off because the network thread was busy", g_stats.skipped_saves);
    }
    Log("round:   %d rollbacks, %d ticks replayed, longest %d; %d saves; waited on %d ticks, slowed down on %d; input delay %d",
        g_stats.rollbacks, g_stats.replayed, g_stats.longest, g_stats.saves, g_stats.waits, g_stats.slowed, g_delay);
    GekkoNetworkStats net = {};
    if (g_session != nullptr) { gekko_network_stats(g_session, 1 - g_setup.local_player, &net); }
    Log("round:   ping %.0f ms, jitter %.1f; %.1f KB/s sent, %.1f received", net.avg_ping, net.jitter, net.kb_sent, net.kb_received);
    Log("round:   %s: %d desyncs reported", g_stats.desyncs != 0 ? "DIFFERENT" : "SAME", g_stats.desyncs);
    LogSounds();
    LogMemoryUse();
    LogTextures();
    NetworkMemoryLog();
}

void DestroySession() {
    if (g_session != nullptr) { gekko_destroy(&g_session); }
    g_incoming.clear();
    g_linger_until = 0;
}

auto GameSessionBroken() -> bool {
    uintptr_t net = NetObject();
    auto flag = [&](uint32_t offset) { return *AsPointer<const uint8_t*>(net + offset) != 0; };
    return !flag(addr::kNetSession) || !flag(addr::kNetExchanging) || std::ranges::any_of(kBrokenFlags, flag);
}

// Gives control back to the game's own netcode.
void Stop(const char* why, bool linger) {
    LogRound(why);
    g_cut_off = g_phase == Phase::kPlaying && !linger && !GameSessionBroken();
    g_phase = Phase::kOff;
    ForgetSaves();
    NetworkMemoryRelease();
    SpectatorsRoundEnd();
    SetVerbose(true);
    uintptr_t net = NetObject();
    // The game measures the time since its last look, and would take the round for a hang.
    *AsPointer<uint32_t*>(net + addr::kNetLastTime) = GameTime();
    if (linger) {
        g_linger_until = NowMs() + kLingerMs;
    } else {
        DestroySession();
    }
}

void PausedTick(const std::function<void()>& tick) {
    g_may_tick = false;
    tick();
}

// Everything GekkoNet asks for, in order. Returns false if a load failed.
auto HandleEvents(const std::function<void()>& tick, bool* advanced) -> bool {
    int count = 0;
    double start = NowMs();
    GekkoGameEvent** events = gekko_update_session(g_session, &count);
    g_cost.network = NowMs() - start;
    int replayed = 0;
    int replayed_here = 0;  // since the last load, without the ticks before the wrong one
    bool replaying = false;
    for (int i = 0; i < count; ++i) {
        const GekkoGameEvent& event = *events[i];
        if (event.type == GekkoAdvanceEvent) {
            Advance(event, tick);
            replaying = event.data.adv.rolling_back;
            if (replaying) {
                ++replayed, ++replayed_here;
            } else {
                *advanced = true;
            }
        } else if (event.type == GekkoSaveEvent) {
            const auto& save = event.data.save;
            // While replaying, only the first tick: its inputs are right now, so the next
            // rollback won't go back further. The later ones may well be wrong again.
            if (!replaying || replayed_here == 1) { SaveIfDue(save.frame); }
            *save.checksum = FightChecksum();
            *save.state_len = sizeof(int);
            std::memcpy(save.state, &save.frame, sizeof(int));
        } else if (event.type == GekkoLoadEvent) {
            int extra = GoBackTo(event.data.load.frame, tick);
            if (extra < 0) {
                Log("round: could not go back to tick %d", event.data.load.frame);
                return false;
            }
            replayed += extra;
            replayed_here = 0;
        }
    }
    g_recent[g_recent_at++ % g_recent.size()] = replayed_here;
    if (replayed != 0) {
        ++g_stats.rollbacks;
        g_stats.replayed += replayed;
        g_cost.replayed = replayed;
        g_stats.longest = std::max(g_stats.longest, replayed);
    }
    return true;
}

// Returns why the session can't go on, or nullptr.
auto HandleNotes() -> const char* {
    int count = 0;
    GekkoSessionEvent** notes = gekko_session_events(g_session, &count);
    const char* why = nullptr;
    for (int i = 0; i < count; ++i) {
        const GekkoSessionEvent& note = *notes[i];
        if (note.type == GekkoSessionStarted) {
            Log("round: both sides are ready after %.0f ms", NowMs() - g_since);
            g_phase = Phase::kPlaying;
        } else if (note.type == GekkoPlayerDisconnected) {
            why = "the other player stopped answering";
        } else if (note.type == GekkoDesyncDetected && ++g_stats.desyncs <= kMostDesyncs) {
            const auto& desync = note.data.desynced;
            Log("round: DESYNC on tick %d: checksum %08x here, %08x there", desync.frame, desync.local_checksum, desync.remote_checksum);
        }
    }
    return why;
}

auto CreateSession() -> bool {
    if (!gekko_create(&g_session, GekkoGameSession)) { return false; }
    GekkoConfig config = {};
    config.num_players = 2;
    config.max_input_prediction_window = kWindow;
    config.input_size = sizeof(NetInput);
    config.state_size = sizeof(int);  // the states themselves stay in our own page store
    config.limited_saving = false;  // it would roll back all the time, just to make a save
    config.desync_detection = true;
    gekko_start(g_session, &config);
    gekko_net_adapter_set(g_session, &g_adapter);
    GekkoNetAddress peer = {&g_setup.peer, sizeof(g_setup.peer)};
    for (int player = 0; player < 2; ++player) {
        bool local = player == g_setup.local_player;
        if (gekko_add_actor(g_session, local ? GekkoLocalPlayer : GekkoRemotePlayer, local ? nullptr : &peer) !=
            player) {
            return false;
        }
    }
    gekko_set_disconnect_timeout(g_session, kTimeoutMs);
    gekko_set_input_prediction_window(g_session, uint8_t(g_rollback_settings.max_rollback.load()));
    g_delay = g_rollback_settings.input_delay;
    gekko_set_local_delay(g_session, g_setup.local_player, uint8_t(g_delay));
    return true;
}

}  // namespace

auto OnlineRoundRunning() -> bool { return g_phase != Phase::kOff; }
auto OnlineRoundMayTick() -> bool { return g_may_tick; }

auto CurrentRoundStatus() -> std::optional<OnlineRoundStatus> {
    if (g_phase != Phase::kPlaying) { return {}; }
    GekkoNetworkStats net = {};
    gekko_network_stats(g_session, 1 - g_setup.local_player, &net);
    return OnlineRoundStatus{
        .ping_ms = net.avg_ping, .input_delay = g_delay, .rollback = *std::ranges::max_element(g_recent)};
}

void OnlineRoundBeforeNativeTick() {
    if (!g_cut_off) { return; }
    if (GameSessionBroken()) {
        Log("round: the game has ended the match");
        g_cut_off = false;
        return;
    }
    *AsPointer<uint16_t*>(NetObject() + addr::kNetWaitedTicks) = addr::kNetWaitedTooLong + 1;
}

void OnlineRoundStart(const OnlineRoundSetup& setup) {
    if (OnlineRoundRunning()) { return; }
    DestroySession();
    g_setup = setup;
    g_saved.clear();
    for (Frame& frame : g_frames) { frame.number = -1, frame.ended = false; }
    g_next = 0;
    g_end_frame = -1;
    g_refused = g_cut_off = false;
    g_stats = {};
    std::ranges::fill(g_recent, 0);
    if (!CreateSession()) {
        Log("round: could not create the session");
        DestroySession();
        return;
    }
    Log("round: start (id %08x), we are player %d", setup.round_id, setup.local_player + 1);
    g_since = NowMs();
    g_phase = Phase::kConnecting;
}

void OnlineRoundCancel(const char* why) {
    if (OnlineRoundRunning()) { Stop(why, false); }
}

void OnlineRoundTick(const std::function<void()>& tick) {
    // Whatever happens below, the game must get exactly one tick that belongs to this frame.
    auto native = [&](const char* why, bool linger) {
        Stop(why, linger);
        tick();
    };
    if (GameSessionBroken()) {
        native("the game's own session ended", false);
        return;
    }

    if (g_phase == Phase::kConnecting) {
        if (g_saved.empty() && g_stats.updates++ == 0) {
            NetworkMemoryProtect();
            SpectatorsRoundStart();
            LogTextures();  // forget what came before
            SetVerbose(false);
            ForgetSaves();
            SaveState(1);  // the first one copies everything, so get it over with
            LogMemoryUse();
        }
        if (NowMs() - g_since > kConnectMs) {
            native("no answer, the game's own netcode carries on", false);
            return;
        }
    }

    if (g_phase == Phase::kConnecting && g_refused) {
        native("the other player plays without rollback", false);
        return;
    }

    double start = NowMs();
    if (g_phase == Phase::kPlaying) {
        // Running ahead means more rollbacks for us than for the other side: let them catch up.
        if (++g_stats.since_slowed > kSlowEvery && gekko_frames_ahead(g_session) > kTooFarAhead) {
            g_stats.since_slowed = 0;
            ++g_stats.slowed;
            gekko_network_poll(g_session);
            PausedTick(tick);
            return;
        }
        if (g_end_frame < 0 && g_delay != g_rollback_settings.input_delay) {
            g_delay = g_rollback_settings.input_delay;
            gekko_set_local_delay(g_session, g_setup.local_player, uint8_t(g_delay));
        }
    }
    NetInput input = ReadLocalInput();
    if (g_end_frame >= 0 && g_next + g_delay >= g_end_frame + kNoInputAfter) { input = 0; }
    gekko_add_local_input(g_session, g_setup.local_player, &input);

    bool advanced = false;
    const int rollbacks = g_stats.rollbacks;
    g_may_tick = true;
    g_cost = {};
    bool success = HandleEvents(tick, &advanced);
    const char* why = HandleNotes();
    if (!success) { why = "a load failed"; }
    if (g_phase == Phase::kPlaying) {
        g_stats.ms.push_back(NowMs() - start);
        g_cost.frame = g_next - 1;
        g_cost.total = g_stats.ms.back();
        auto& slowest = g_stats.slowest;
        slowest.insert(
            std::ranges::upper_bound(slowest, g_cost,
                                     [](const Cost& left, const Cost& right) { return left.total > right.total; }),
            g_cost);
        if (slowest.size() > kSlowest) { slowest.pop_back(); }
        if (g_stats.rollbacks != rollbacks) { g_stats.rollback_ms.push_back(g_stats.ms.back()); }
    }
    if (why == nullptr && advanced) {
        LogMatchState();
        int final_frame = g_next - 1 - kFinal;
        if (final_frame >= 0) { SpectatorsSend(At(final_frame).recorded); }
        if (g_end_frame < 0 && final_frame >= 0 && At(final_frame).ended) { g_end_frame = final_frame; }
        if (g_end_frame >= 0 && g_next - 1 >= g_end_frame + kLastTick) {
            Stop("the round is over", true);
            return;
        }
    }
    if (why != nullptr) {
        Stop(why, false);
        if (!advanced) { tick(); }
        return;
    }
    if (!advanced) {
        if (g_phase == Phase::kPlaying) { ++g_stats.waits; }
        PausedTick(tick);
    }
}

void OnlineRoundIdle() {
    if (g_session == nullptr || OnlineRoundRunning()) { return; }
    if (NowMs() > g_linger_until) {
        DestroySession();
    } else {
        gekko_network_poll(g_session);
    }
}

void OnlineRoundPacket(uint32_t round_id, const void* data, uint32_t size) {
    if (g_session == nullptr || round_id != g_setup.round_id || g_incoming.size() > kMostIncoming) { return; }
    const auto* bytes = static_cast<const uint8_t*>(data);
    g_incoming.push_back({{bytes, bytes + size}});
}

void OnlineRoundRefused(uint32_t round_id) {
    if (OnlineRoundRunning() && round_id == g_setup.round_id) { g_refused = true; }
}

}  // namespace bsr

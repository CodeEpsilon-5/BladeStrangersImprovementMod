#include "netplay.h"

#include <gekkonet.h>

#include <algorithm>
#include <cstring>
#include <map>
#include <vector>

#include "fight.h"
#include "inputs.h"
#include "log.h"
#include "sounds.h"
#include "state.h"
#include "textures.h"

namespace bsr {
namespace {

constexpr int kRollback = 7;                // ticks replayed on every real tick
constexpr size_t kSaves = kRollback + 2;    // GekkoNet goes back check_distance = 8 frames
constexpr int kWatchTicks = 60;             // first, find the fields that drawing changes
constexpr int kSessionTicks = 1200;

// What travels over the network: the buttons one player holds.
using NetInput = uint32_t;

struct Frame {
    int number = -1000;
    NetInput held[2] = {};
    TickInputs rest;
    std::vector<uint8_t> after;  // the fight when this frame was first played
};
constexpr int kFrames = 32;
Frame g_frames[kFrames];
Frame& At(int number) { return g_frames[unsigned(number + kFrames) % kFrames]; }

GekkoSession* g_session = nullptr;
bool g_running = false;
int g_ticks = 0;
std::vector<int> g_saved;  // the frame of every save we hold, newest last
FightSampler g_fight;
std::vector<bool> g_drawing;  // per dword of a sample
std::vector<uint8_t> g_now, g_before_draw;
std::map<size_t, int> g_diffs;
int g_replayed = 0, g_wrong = 0, g_desyncs = 0;
double g_total_ms = 0, g_worst_ms = 0;

void Sample() {
    g_now.resize(g_fight.Size());
    g_fight.Take(g_now.data());
}

uint32_t Checksum() {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < g_drawing.size(); ++i) {
        if (g_drawing[i]) continue;
        uint32_t v;
        std::memcpy(&v, &g_now[i * 4], 4);
        h = (h ^ v) * 16777619u;
        h ^= h >> 15;
    }
    return h;
}

void Compare(const Frame& f) {
    ++g_replayed;
    bool wrong = false;
    for (size_t i = 0; i < g_drawing.size(); ++i) {
        if (g_drawing[i] || std::memcmp(&g_now[i * 4], &f.after[i * 4], 4) == 0) continue;
        ++g_diffs[i];
        wrong = true;
    }
    g_wrong += wrong;
}

void Advance(const GekkoGameEvent& e, const std::function<void()>& tick) {
    const auto& adv = e.data.adv;
    Frame& f = At(adv.frame);
    const Frame& previous = At(adv.frame - 1);
    f.number = adv.frame;
    std::memcpy(f.held, adv.inputs, sizeof(f.held));
    PlayerButtons b;
    for (int i = 0; i < 2; ++i) {
        // Pressed and released follow from the frame before, so every machine agrees on them.
        NetInput before = previous.number == adv.frame - 1 ? previous.held[i] : 0;
        b.device[i] = PlayerDevice(i);
        b.value[i] = {f.held[i], f.held[i] & ~before, before & ~f.held[i]};
    }
    InputsForce(b, f.rest, adv.rolling_back);
    tick();
    InputsLive();
    Sample();
    if (adv.rolling_back) Compare(f);
    else f.after = g_now;
}

void Stop(const char* why) {
    if (g_session) gekko_destroy(&g_session);
    g_running = false;
    SaveState(1);  // drop the history
    SetVerbose(true);
    InputCounts c = TakeInputCounts();
    int played = std::max(g_ticks - kWatchTicks, 1);
    Log("GEKKO: %s after %d ticks: average %.2f ms per tick, worst %.2f", why, g_ticks - kWatchTicks,
        g_total_ms / played, g_worst_ms);
    Log("GEKKO:   %s: %d desyncs reported, %d ticks replayed, %d came out different, %d reads of other devices",
        g_desyncs || g_wrong ? "DIFFERENT" : g_replayed ? "PASS" : "NOTHING TESTED", g_desyncs, g_replayed, g_wrong,
        c.unrecorded);
    LogSounds();
    LogTextures();
    int lines = 0;
    for (auto& [i, n] : g_diffs)
        if (++lines <= 100) Log("GEKKO:     %s differed on %d ticks", g_fight.NameOf(i * 4).c_str(), n);
}

bool StartSession() {
    if (!gekko_create(&g_session, GekkoStressSession)) return false;
    GekkoConfig config = {};
    config.num_players = 2;
    config.input_size = sizeof(NetInput);
    config.state_size = sizeof(int);  // the states themselves stay in our own page store
    config.check_distance = kRollback + 1;
    config.desync_detection = true;
    gekko_start(g_session, &config);
    for (int i = 0; i < 2; ++i)
        if (gekko_add_actor(g_session, GekkoLocalPlayer, nullptr) != i) return false;
    return true;
}

// Everything the session asks for, in order. False if a load failed.
bool HandleEvents(const std::function<void()>& tick) {
    int count = 0;
    bool loaded = false, saved_since = false;  // in this update
    GekkoGameEvent** events = gekko_update_session(g_session, &count);
    for (int i = 0; i < count; ++i) {
        const GekkoGameEvent& e = *events[i];
        if (e.type == GekkoAdvanceEvent) {
            Advance(e, tick);
        } else if (e.type == GekkoSaveEvent) {
            const auto& save = e.data.save;
            // The next rollback goes back to the first frame this one replays, so only that one
            // is saved, as limited saving does online. The stress session always asks for all.
            if (!saved_since) {
                SaveState(kSaves);
                g_saved.push_back(save.frame);
                if (g_saved.size() > kSaves) g_saved.erase(g_saved.begin());
            }
            if (loaded) saved_since = true;
            Sample();
            *save.checksum = Checksum();
            *save.state_len = sizeof(int);
            std::memcpy(save.state, &save.frame, sizeof(int));
        } else if (e.type == GekkoLoadEvent) {
            int frame = e.data.load.frame;
            auto it = std::find(g_saved.begin(), g_saved.end(), frame);
            if (it == g_saved.end() || !LoadState(size_t(g_saved.end() - it) - 1)) return false;
            g_saved.erase(it + 1, g_saved.end());
            loaded = true;
        }
    }
    GekkoSessionEvent** notes = gekko_session_events(g_session, &count);
    for (int i = 0; i < count; ++i) {
        if (notes[i]->type != GekkoDesyncDetected) continue;
        const auto& d = notes[i]->data.desynced;
        if (++g_desyncs <= 10)
            Log("GEKKO: desync on frame %d: checksum %08x, first time %08x", d.frame, d.local_checksum,
                d.remote_checksum);
    }
    return true;
}

}  // namespace

bool NetplayRunning() { return g_running; }

void NetplayStressStart() {
    if (g_running) return;
    SaveState(1);
    if (!g_fight.Find()) return;
    g_drawing.assign(g_fight.Size() / 4, false);
    for (auto& f : g_fight.Fighters())
        for (uint32_t off = 0; off < f.size; off += 4)
            if (KnownDrawingField(off)) g_drawing[(f.sample_offset + off) / 4] = true;
    for (Frame& f : g_frames) f.number = -1000;
    g_diffs.clear();
    g_saved.clear();
    g_ticks = g_replayed = g_wrong = g_desyncs = 0;
    g_total_ms = g_worst_ms = 0;
    TakeInputCounts();
    SetVerbose(false);
    g_running = true;
    LogTextures();  // forget what came before
    Log("GEKKO: start, player devices %#x and %#x", (unsigned)PlayerDevice(0), (unsigned)PlayerDevice(1));
}

void NetplayTick(const std::function<void()>& tick) {
    if (!g_fight.Alive()) {
        Stop("the match ended");
        tick();
        return;
    }
    if (g_ticks < kWatchTicks) {
        Sample();
        if (g_ticks)  // whatever changed since the previous tick ended was changed by drawing
            for (size_t i = FightSampler::kRngBytes / 4; i < g_drawing.size(); ++i)
                if (std::memcmp(&g_now[i * 4], &g_before_draw[i * 4], 4) != 0) g_drawing[i] = true;
        ++g_ticks;
        tick();
        Sample();
        g_before_draw = g_now;
        return;
    }
    if (!g_session && !StartSession()) {
        Stop("could not start the session");
        tick();
        return;
    }
    double start = NowMs();
    for (int i = 0; i < 2; ++i) {
        Buttons live = ReadLiveButtons(PlayerDevice(i));
        NetInput input = live.held | live.pressed;  // a tap shorter than a tick still counts
        gekko_add_local_input(g_session, i, &input);
    }
    bool ok = HandleEvents(tick);
    double took = NowMs() - start;
    g_total_ms += took;
    g_worst_ms = std::max(g_worst_ms, took);
    ++g_ticks;
    if (!ok) Stop("a load failed");
    else if (g_ticks == kWatchTicks + kSessionTicks) Stop("done");
}

}  // namespace bsr

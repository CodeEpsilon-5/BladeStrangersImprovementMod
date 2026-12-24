#include "netplay.h"

#include <gekkonet.h>

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <vector>

#include "fight.h"
#include "fnv.h"
#include "inputs.h"
#include "log.h"
#include "sounds.h"
#include "state.h"
#include "textures.h"

namespace bsr {
namespace {

constexpr int kNoFrame = -1000;  // for a Frame that isn't in use
constexpr int kHashShift = 15;
constexpr int kMostFields = 100, kMostDesyncs = 10;  // in the log

constexpr int kRollback = 7;                // ticks replayed on every real tick
constexpr size_t kSaves = kRollback + 2;    // GekkoNet goes back check_distance = 8 frames
constexpr int kWatchTicks = 60;             // first, find the fields that drawing changes
constexpr int kSessionTicks = 1200;

// What travels over the network: the buttons one player holds.
using NetInput = uint32_t;

struct Frame {
    int number = kNoFrame;
    std::array<NetInput, 2> held = {};
    TickInputs rest;
    std::vector<uint8_t> after;  // the fight when this frame was first played
};
constexpr int kFrames = 32;
std::array<Frame, kFrames> g_frames;
auto At(int number) -> Frame& { return g_frames[unsigned(number + kFrames) % kFrames]; }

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

auto Checksum() -> uint32_t {
    uint32_t hash = kFnvStart;
    for (size_t i = 0; i < g_drawing.size(); ++i) {
        if (g_drawing[i]) { continue; }
        uint32_t field;
        std::memcpy(&field, &g_now[i * 4], 4);
        hash = (hash ^ field) * kFnvPrime;
        hash ^= hash >> kHashShift;
    }
    return hash;
}

void Compare(const Frame& frame) {
    ++g_replayed;
    bool wrong = false;
    for (size_t i = 0; i < g_drawing.size(); ++i) {
        if (g_drawing[i] || std::memcmp(&g_now[i * 4], &frame.after[i * 4], 4) == 0) { continue; }
        ++g_diffs[i];
        wrong = true;
    }
    g_wrong += static_cast<int>(wrong);
}

void Advance(const GekkoGameEvent& event, const std::function<void()>& tick) {
    const auto& adv = event.data.adv;
    Frame& frame = At(adv.frame);
    const Frame& previous = At(adv.frame - 1);
    frame.number = adv.frame;
    std::memcpy(frame.held.data(), adv.inputs, sizeof(frame.held));
    PlayerButtons buttons;
    for (size_t i = 0; i < buttons.device.size(); ++i) {
        // Pressed and released follow from the frame before, so every machine agrees on them.
        NetInput before = previous.number == adv.frame - 1 ? previous.held[i] : 0;
        buttons.device[i] = PlayerDevice(int(i));
        buttons.value[i] = {
            .held = frame.held[i], .pressed = frame.held[i] & ~before, .released = before & ~frame.held[i]};
    }
    InputsForce(buttons, frame.rest, adv.rolling_back);
    tick();
    InputsLive();
    Sample();
    if (adv.rolling_back) {
        Compare(frame);
    } else {
        frame.after = g_now;
    }
}

void Stop(const char* why) {
    if (g_session != nullptr) { gekko_destroy(&g_session); }
    g_running = false;
    SaveState(1);  // drop the history
    SetVerbose(true);
    InputCounts counts = TakeInputCounts();
    int played = std::max(g_ticks - kWatchTicks, 1);
    Log("GEKKO: %s after %d ticks: average %.2f ms per tick, worst %.2f", why, g_ticks - kWatchTicks,
        g_total_ms / played, g_worst_ms);
    const char* verdict = g_replayed != 0 ? "PASS" : "NOTHING TESTED";
    if (g_desyncs != 0 || g_wrong != 0) { verdict = "DIFFERENT"; }
    Log("GEKKO:   %s: %d desyncs reported, %d ticks replayed, %d came out different, %d reads of other devices",
        verdict, g_desyncs, g_replayed, g_wrong, counts.unrecorded);
    LogSounds();
    LogTextures();
    int lines = 0;
    for (auto& [index, count] : g_diffs) {
        if (++lines <= kMostFields) {
            Log("GEKKO:     %s differed on %d ticks", g_fight.NameOf(index * 4).c_str(), count);
        }
    }
}

auto StartSession() -> bool {
    if (!gekko_create(&g_session, GekkoStressSession)) { return false; }
    GekkoConfig config = {};
    config.num_players = 2;
    config.input_size = sizeof(NetInput);
    config.state_size = sizeof(int);  // the states themselves stay in our own page store
    config.check_distance = kRollback + 1;
    config.desync_detection = true;
    gekko_start(g_session, &config);
    for (int i = 0; i < 2; ++i) {
        if (gekko_add_actor(g_session, GekkoLocalPlayer, nullptr) != i) { return false; }
    }
    return true;
}

// Everything the session asks for, in order. False if a load failed.
auto HandleEvents(const std::function<void()>& tick) -> bool {
    int count = 0;
    bool loaded = false;
    bool saved_since = false;  // in this update
    GekkoGameEvent** events = gekko_update_session(g_session, &count);
    for (int i = 0; i < count; ++i) {
        const GekkoGameEvent& event = *events[i];
        if (event.type == GekkoAdvanceEvent) {
            Advance(event, tick);
        } else if (event.type == GekkoSaveEvent) {
            const auto& save = event.data.save;
            // The next rollback goes back to the first frame this one replays, so only that one
            // is saved, as limited saving does online. The stress session always asks for all.
            if (!saved_since) {
                SaveState(kSaves);
                g_saved.push_back(save.frame);
                if (g_saved.size() > kSaves) { g_saved.erase(g_saved.begin()); }
            }
            if (loaded) { saved_since = true; }
            Sample();
            *save.checksum = Checksum();
            *save.state_len = sizeof(int);
            std::memcpy(save.state, &save.frame, sizeof(int));
        } else if (event.type == GekkoLoadEvent) {
            int frame = event.data.load.frame;
            auto saved = std::ranges::find(g_saved, frame);
            if (saved == g_saved.end() || !LoadState(size_t(g_saved.end() - saved) - 1)) { return false; }
            g_saved.erase(saved + 1, g_saved.end());
            loaded = true;
        }
    }
    GekkoSessionEvent** notes = gekko_session_events(g_session, &count);
    for (int i = 0; i < count; ++i) {
        if (notes[i]->type != GekkoDesyncDetected) { continue; }
        const auto& desync = notes[i]->data.desynced;
        if (++g_desyncs <= kMostDesyncs) {
            Log("GEKKO: desync on frame %d: checksum %08x, first time %08x", desync.frame, desync.local_checksum,
                desync.remote_checksum);
        }
    }
    return true;
}

}  // namespace

auto NetplayRunning() -> bool { return g_running; }

void NetplayStressStart() {
    if (g_running) { return; }
    SaveState(1);
    if (!g_fight.Find()) { return; }
    g_drawing.assign(g_fight.Size() / 4, false);
    for (const auto& fighter : g_fight.Fighters()) {
        for (uint32_t off = 0; off < fighter.size; off += 4) {
            if (KnownDrawingField(off)) { g_drawing[(fighter.sample_offset + off) / 4] = true; }
        }
    }
    for (Frame& frame : g_frames) { frame.number = kNoFrame; }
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
        if (g_ticks != 0) {  // whatever changed since the previous tick ended was changed by drawing
            for (size_t i = FightSampler::kRngBytes / 4; i < g_drawing.size(); ++i) {
                if (std::memcmp(&g_now[i * 4], &g_before_draw[i * 4], 4) != 0) { g_drawing[i] = true; }
            }
        }
        ++g_ticks;
        tick();
        Sample();
        g_before_draw = g_now;
        return;
    }
    if (g_session == nullptr && !StartSession()) {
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
    bool success = HandleEvents(tick);
    double took = NowMs() - start;
    g_total_ms += took;
    g_worst_ms = std::max(g_worst_ms, took);
    ++g_ticks;
    if (!success) {
        Stop("a load failed");
    } else if (g_ticks == kWatchTicks + kSessionTicks) {
        Stop("done");
    }
}

}  // namespace bsr

#include "stress.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <map>
#include <vector>

#include "fight.h"
#include "graphics.h"
#include "inputs.h"
#include "log.h"
#include "sounds.h"
#include "state.h"
#include "textures.h"
#include "units.h"

namespace bsr {
namespace {

constexpr size_t kUsualPercent = 99;  // slower ticks than this are the exceptions

struct Stage {
    const char* name;
    size_t rollback;  // ticks to go back, every tick
    // Save only once per rollback, like GekkoNet's limited saving: right after the first
    // replayed tick, which is the state the next rollback will need.
    bool one_save = false;
    bool until_round = false;  // go on until a round change is behind us
};
constexpr auto kStages =
    std::to_array<Stage>({{.name = "save every tick", .rollback = 0},
                          {.name = "roll back 1 tick, every tick", .rollback = 1},
                          {.name = "roll back 7 ticks, every tick", .rollback = 7},
                          {.name = "roll back 7 ticks, every tick, one save each", .rollback = 7, .one_save = true},
                          {.name = "roll back 7 ticks, every tick, through a round change",
                           .rollback = 7,
                           .one_save = true,
                           .until_round = true}});
constexpr int kStageTicks = 300;
constexpr int kMaxRoundTicks = 3 * 60 * 60;  // how long to wait for the round change
constexpr size_t kHistory = 8;  // the newest tick plus the 7 we go back

struct Tick {
    TickInputs inputs;
    std::vector<uint8_t> after;
};

struct Times {
    std::vector<double> ms;
    void Add(double time) { ms.push_back(time); }
    void Report(const char* what) {
        if (ms.empty()) { return; }
        std::ranges::sort(ms);
        double sum = 0;
        for (double time : ms) { sum += time; }
        Log("STRESS:   %-34s %6zu times: average %.2f ms, median %.2f, 99%% under %.2f, worst %.2f", what, ms.size(),
            sum / double(ms.size()), ms[ms.size() / 2], ms[ms.size() * kUsualPercent / kPercent], ms.back());
        ms.clear();
    }
};

int g_stage = -1, g_ticks = 0;
uint32_t g_round = 0;       // at the start of the stage
int g_round_changed = -1;  // g_ticks when the next round started
uint64_t g_count = 0;  // ticks since the start; tick n is in g_history[n % kHistory]
std::array<Tick, kHistory> g_history;
FightSampler g_fight;
std::vector<bool> g_drawing;  // per dword of a sample
std::vector<uint8_t> g_now;
Times g_save, g_load, g_tick, g_total, g_drawing_time;
Times g_save_ask, g_load_ask;
size_t g_saves_timed = 0, g_save_written = 0, g_save_changed = 0, g_load_written = 0, g_loads_timed = 0;
Times g_load_sounds, g_load_find, g_load_write, g_load_graphics;
size_t g_marked = 0;  // graphics buffers to send again
int g_replayed = 0, g_wrong = 0;
// Every field that came out different in this stage, by its dword index in a sample.
struct FieldDiff {
    int ticks = 0;
    uint64_t first_tick = 0;
    uint32_t was = 0, now = 0;  // on that first tick
};
std::map<size_t, FieldDiff> g_diffs;

void Sample() {
    g_now.resize(g_fight.Size());
    g_fight.Take(g_now.data());
}

void InitDrawing() {
    g_drawing.assign(g_fight.Size() / 4, false);
    for (const auto& fighter : g_fight.Fighters()) {
        for (uint32_t off = 0; off < fighter.size; off += 4) {
            if (KnownDrawingField(off)) { g_drawing[(fighter.sample_offset + off) / 4] = true; }
        }
    }
}

// Whatever changed since the previous tick ended was changed by drawing.
void MarkDrawing(const std::vector<uint8_t>& after_previous) {
    Sample();
    for (size_t i = FightSampler::kRngBytes / 4; i < g_drawing.size(); ++i) {
        if (std::memcmp(&g_now[i * 4], &after_previous[i * 4], 4) != 0) { g_drawing[i] = true; }
    }
}

void Compare(const Tick& expected, uint64_t n) {
    Sample();
    ++g_replayed;
    int differ = 0;
    for (size_t i = 0; i < g_drawing.size(); ++i) {
        if (g_drawing[i] || std::memcmp(&g_now[i * 4], &expected.after[i * 4], 4) == 0) { continue; }
        ++differ;
        FieldDiff& diff = g_diffs[i];
        if ((diff.ticks++) != 0) { continue; }
        diff.first_tick = n;
        std::memcpy(&diff.was, &expected.after[i * 4], 4);
        std::memcpy(&diff.now, &g_now[i * 4], 4);
    }
    if (differ != 0) { ++g_wrong; }
}

void ReportDiffs() {
    constexpr size_t kMaxLines = 100;
    size_t lines = 0;
    for (auto& [index, diff] : g_diffs) {
        if (++lines > kMaxLines) { break; }
        Log("STRESS:     %s differed on %d ticks, first on tick %llu: was %08x, now %08x", g_fight.NameOf(index * 4).c_str(),
            diff.ticks, (unsigned long long)diff.first_tick, diff.was, diff.now);
    }
    if (g_diffs.size() > kMaxLines) { Log("STRESS:     and %zu more fields", g_diffs.size() - kMaxLines); }
    g_diffs.clear();
}

void RunTick(const std::function<void()>& tick) {
    double start = NowMs();
    tick();
    g_tick.Add(NowMs() - start);
    InputsLive();
}

void SaveNow() {
    SaveState(kHistory);
    g_save.Add(LastSaveLoadMs());
    DirtyStats dirty = LastDirtyStats();
    g_save_ask.Add(dirty.ask_ms);
    g_save_written += dirty.written;
    g_save_changed += dirty.changed;
    ++g_saves_timed;
}

void LoadNow(size_t back) {
    LoadState(back);
    g_load.Add(LastSaveLoadMs());
    LoadParts parts = LastLoadParts();
    DirtyStats dirty = LastDirtyStats();
    g_load_ask.Add(dirty.ask_ms);
    g_load_written += dirty.written;
    ++g_loads_timed;
    g_load_sounds.Add(parts.sounds);
    g_load_find.Add(parts.find);
    g_load_write.Add(parts.write);
    g_load_graphics.Add(parts.graphics);
    g_marked += GraphicsMarked();
}

void EndStage(bool last = false) {
    Log("STRESS: %s, %d ticks:", kStages[size_t(g_stage)].name, g_ticks);
    if (kStages[size_t(g_stage)].until_round) {
        if (g_round_changed >= 0) {
            Log("STRESS:   the round changed on tick %d", g_round_changed);
        } else {
            Log("STRESS:   NO ROUND CHANGE SEEN");
        }
    }
    g_save.Report("save");
    g_save_ask.Report("save: ask which pages were written");
    g_load.Report("load");
    g_load_ask.Report("load: ask which pages were written");
    Log("STRESS:   pages per save: %zu written, %zu changed; per load: %zu written",
        g_save_written / std::max<size_t>(g_saves_timed, 1), g_save_changed / std::max<size_t>(g_saves_timed, 1),
        g_load_written / std::max<size_t>(g_loads_timed, 1));
    g_saves_timed = g_save_written = g_save_changed = g_load_written = g_loads_timed = 0;
    g_load_sounds.Report("load: sounds");
    g_load_find.Report("load: find what changed");
    g_load_write.Report("load: put it back");
    g_load_graphics.Report("load: graphics");
    g_tick.Report("one game tick");
    g_total.Report("everything, per real tick");
    g_drawing_time.Report("the game drawing one frame");
    LogTextures();
    if (kStages[size_t(g_stage)].rollback != 0) {
        Log("STRESS:   %.0f graphics buffers to send again per load", double(g_marked) / std::max(g_ticks, 1));
    }
    g_marked = 0;
    InputCounts counts = TakeInputCounts();
    if (kStages[size_t(g_stage)].rollback != 0) {
        Log("STRESS:   %s: %d ticks replayed, %d came out different (%d unrecorded button reads)",
            g_wrong != 0 ? "DIFFERENT" : "PASS", g_replayed, g_wrong, counts.unrecorded);
    }
    LogSounds();
    ReportDiffs();
    g_replayed = g_wrong = 0;
    g_ticks = 0;
    SetVerbose(true);  // one save with the full check: did we miss any changed page?
    SaveState(kHistory);
    SetVerbose(false);
    g_count = 0;  // that save isn't a tick, so start a new history
    g_round = FightSampler::RoundIndex();
    g_round_changed = -1;
    if (++g_stage < std::ssize(kStages) && !last) { return; }
    g_stage = -1;
    MeasureDrawing(nullptr);
    SaveState(1);  // drop the history
    SetVerbose(true);
    Log("STRESS: done");
}

}  // namespace

auto StressRunning() -> bool { return g_stage >= 0; }

void StressStart() {
    if (StressRunning()) { return; }
    SaveState(1);
    if (!g_fight.Find()) { return; }
    InitDrawing();
    TakeInputCounts();
    g_count = 0;
    g_ticks = g_replayed = g_wrong = 0;
    g_diffs.clear();
    g_stage = 0;
    g_round = FightSampler::RoundIndex();
    g_round_changed = -1;
    SetVerbose(false);
    MeasureDrawing([](double milliseconds) { g_drawing_time.Add(milliseconds); });
    LogTextures();  // forget what came before
    Log("STRESS: start");
}

void StressTick(const std::function<void()>& tick) {
    if (!g_fight.Alive()) {
        Log("STRESS: the match ended");
        EndStage(true);
        tick();
        return;
    }
    double start = NowMs();
    if (g_count != 0) { MarkDrawing(g_history[(g_count - 1) % kHistory].after); }
    const uint64_t number = g_count++;
    Tick& now = g_history[number % kHistory];
    InputsRecord(now.inputs);
    RunTick(tick);
    Sample();
    now.after = g_now;
    const size_t back = kStages[size_t(g_stage)].rollback;
    const bool one_save = kStages[size_t(g_stage)].one_save;
    if (!one_save || number == 0) { SaveNow(); }

    // Saves hold the state after ticks n-7 .. n, newest last. With one save per rollback,
    // the newest is the one after tick n-7.
    if (back != 0 && number >= (one_save ? back : kHistory)) {
        LoadNow(one_save ? 0 : back);
        for (uint64_t i = number - back + 1; i <= number; ++i) {
            const Tick& old = g_history[i % kHistory];
            InputsReplay(old.inputs);
            RunTick(tick);
            Compare(old, i);
            if (!one_save || i == number - back + 1) { SaveNow(); }
        }
    }
    g_total.Add(NowMs() - start);
    ++g_ticks;
    if (!kStages[size_t(g_stage)].until_round) {
        if (g_ticks == kStageTicks) { EndStage(); }
        return;
    }
    if (g_round_changed < 0 && g_fight.Alive() && FightSampler::RoundIndex() != g_round) { g_round_changed = g_ticks; }
    if (g_round_changed >= 0 ? g_ticks == g_round_changed + kStageTicks : g_ticks == kMaxRoundTicks) { EndStage(); }
}

}  // namespace bsr

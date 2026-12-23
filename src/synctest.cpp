#include "synctest.h"

#include <windows.h>

#include <algorithm>
#include <cstring>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "fight.h"
#include "inputs.h"
#include "log.h"
#include "rng_trace.h"
#include "rtti.h"
#include "state.h"
#include "watch.h"

namespace bsr {
namespace {

constexpr int kSyncTicks = 360;  // 6 seconds
struct ObjectHash {
    uint32_t size, hash;
};

enum class Phase { kIdle, kRecord, kReplay };
Phase g_phase = Phase::kIdle;
int g_index = 0;
std::vector<TickInputs> g_inputs;
FightSampler g_fight;
std::vector<uint8_t> g_samples;  // per tick: one FightSampler sample
std::unordered_map<uintptr_t, ObjectHash> g_end_state;
// Per 4-byte field of a sample: when and how often the replay differed.
struct FieldDiff {
    int first_tick = -1, ticks = 0;
    uint32_t first_run = 0, replay = 0;  // values on that first tick
};
std::vector<FieldDiff> g_fields;
// Fields to put watchpoints on in the next test: (fighter index, offset). Afterwards the
// earliest fields to differ that have not been watched yet take their place.
std::vector<std::pair<int, uint32_t>> g_watch;
std::set<std::pair<int, uint32_t>> g_watched;
// Fields that change between ticks belong to drawing and interpolation. How often that code
// runs depends on the frame rate, so they may differ without the fight being different.
std::vector<bool> g_drawing;
std::vector<uint8_t> g_after_tick;
int g_first_rng_diff = -1;

uint32_t Hash(const void* p, uint32_t size) {
    auto* w = static_cast<const uint32_t*>(p);
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < size / 4; ++i) h = (h ^ w[i]) * 16777619u;
    return h;
}

void CountDifferences(const uint8_t* first, const uint8_t* second) {
    for (size_t i = 0; i < g_fields.size(); ++i) {
        uint32_t a, b;
        std::memcpy(&a, first + i * 4, 4);
        std::memcpy(&b, second + i * 4, 4);
        if (a == b) continue;
        FieldDiff& f = g_fields[i];
        if (f.ticks++ == 0) {
            f.first_tick = g_index;
            f.first_run = a;
            f.replay = b;
        }
    }
}

void MarkDrawingFields() {
    if (g_after_tick.empty()) return;
    std::vector<uint8_t> now(g_fight.Size());
    g_fight.Take(now.data());
    for (size_t i = 0; i < g_drawing.size(); ++i)
        if (std::memcmp(&now[i * 4], &g_after_tick[i * 4], 4) != 0) g_drawing[i] = true;
}

// Logs every field of the fight that ever differed, earliest first, and picks the next
// watchpoints. Returns the first tick with a difference that matters, or -1.
int ReportFields() {
    int first_diff = -1;
    g_watch.clear();
    size_t base = 5;  // the battle RNG comes first in a sample
    for (size_t fi = 0; fi < g_fight.Fighters().size(); ++fi) {
        auto& f = g_fight.Fighters()[fi];
        std::vector<uint32_t> bad;
        std::string drawing;
        int drawing_differ = 0;
        for (uint32_t i = 0; i < f.size / 4; ++i) {
            bool draw = g_drawing[base + i], known = KnownDrawingField(i * 4);
            if (draw && !known) {
                char off[12];
                snprintf(off, sizeof(off), " %x", i * 4);
                if (drawing.size() < 600) drawing += off;
            }
            if (!g_fields[base + i].ticks) continue;
            if (draw || known) ++drawing_differ; else bad.push_back(i);
        }
        std::stable_sort(bad.begin(), bad.end(), [&](uint32_t x, uint32_t y) {
            return g_fields[base + x].first_tick < g_fields[base + y].first_tick;
        });
        Log("SYNCTEST: %s: %zu fight fields differed at some point, plus %d drawing-only fields",
            f.name.c_str(), bad.size(), drawing_differ);
        Log("    drawing-only offsets besides the known ones:%s", drawing.c_str());
        if (!bad.empty()) {
            int t = g_fields[base + bad[0]].first_tick;
            if (first_diff < 0 || t < first_diff) first_diff = t;
        }
        for (size_t k = 0; k < bad.size() && k < 40; ++k) {
            const FieldDiff& d = g_fields[base + bad[k]];
            float x, y;
            std::memcpy(&x, &d.first_run, 4);
            std::memcpy(&y, &d.replay, 4);
            Log("    +%#x: from tick %d, on %d ticks: first run %08x (%g), replay %08x (%g)",
                bad[k] * 4, d.first_tick, d.ticks, d.first_run, x, d.replay, y);
        }
        int picked = 0;
        for (uint32_t i : bad) {
            std::pair<int, uint32_t> w{int(fi), i * 4};
            if (picked < 2 && !g_watched.count(w)) { g_watch.push_back(w); ++picked; }
        }
        base += f.size / 4;
    }
    int others = 0;
    for (size_t i = base; i < g_fields.size(); ++i) {  // the round and the other objects
        const FieldDiff& d = g_fields[i];
        if (!d.ticks || g_drawing[i]) continue;
        if (first_diff < 0 || d.first_tick < first_diff) first_diff = d.first_tick;
        if (++others <= 40)
            Log("    %s: from tick %d, on %d ticks: first run %08x, replay %08x", g_fight.NameOf(i * 4).c_str(),
                d.first_tick, d.ticks, d.first_run, d.replay);
    }
    Log("SYNCTEST: round and other objects: %d fields differed", others);
    return first_diff;
}

// Which allocated blocks of the Main heap ended up different, grouped by class.
void CompareEndState() {
    std::unordered_map<std::string, int> differing;
    size_t same = 0, diff = 0, missing = 0, extra = 0;
    std::unordered_map<uintptr_t, ObjectHash> now;
    ForEachMainBlock([&](uintptr_t p, uint32_t size) { now[p] = {size, Hash(reinterpret_cast<void*>(p), size)}; });
    for (auto& [p, h] : g_end_state) {
        auto it = now.find(p);
        if (it == now.end() || it->second.size != h.size) { ++missing; continue; }
        if (it->second.hash == h.hash) { ++same; continue; }
        ++diff;
        const char* cls = ClassNameOf(p);
        ++differing[cls ? cls : "(no class) " + std::to_string(h.size) + " bytes"];
    }
    for (auto& [p, h] : now) if (!g_end_state.count(p)) ++extra;
    Log("SYNCTEST: Main heap after %d ticks: %zu blocks identical, %zu differ, %zu missing, %zu extra",
        kSyncTicks, same, diff, missing, extra);
    std::vector<std::pair<std::string, int>> top(differing.begin(), differing.end());
    std::sort(top.begin(), top.end(), [](auto& x, auto& y) { return x.second > y.second; });
    for (size_t i = 0; i < top.size() && i < 25; ++i) Log("    %4d x %s", top[i].second, top[i].first.c_str());
}

}  // namespace

bool SyncTestRunning() { return g_phase != Phase::kIdle; }

void SyncTestStart() {
    if (SyncTestRunning()) return;
    SaveState(1);
    if (!g_fight.Find()) return;
    for (auto& f : g_fight.Fighters()) Log("SYNCTEST: fighter %s at %#x", f.name.c_str(), (unsigned)f.addr);
    g_inputs.assign(kSyncTicks, {});
    g_samples.assign(g_fight.Size() * kSyncTicks, 0);
    g_index = 0;
    g_fields.assign(g_fight.Size() / 4, {});
    g_drawing.assign(g_fight.Size() / 4, false);
    g_after_tick.clear();
    TakeInputCounts();
    g_first_rng_diff = -1;
    g_phase = Phase::kRecord;
    std::vector<WatchTarget> targets;
    for (auto& [fi, off] : g_watch) {
        if (fi >= int(g_fight.Fighters().size()) || off >= g_fight.Fighters()[fi].size) continue;
        char off_text[16];
        snprintf(off_text, sizeof(off_text), "+%#x", off);
        targets.push_back({g_fight.Fighters()[fi].addr + off, g_fight.Fighters()[fi].name + off_text});
        g_watched.insert({fi, off});
    }
    WatchStart(targets);
    WatchRun(0);
    RngTraceStart(false);
    Log("SYNCTEST: recording %d ticks", kSyncTicks);
}

void SyncTestBeforeTick() {
    if (g_phase == Phase::kIdle) return;
    MarkDrawingFields();
    if (g_phase == Phase::kRecord && g_index == kSyncTicks) {
        g_end_state.clear();
        ForEachMainBlock([](uintptr_t p, uint32_t size) {
            g_end_state[p] = {size, Hash(reinterpret_cast<void*>(p), size)};
        });
        WatchRun(-1);
        RngTraceStop();
        if (!LoadState(0)) { WatchStopAndReport(); g_phase = Phase::kIdle; return; }
        WatchRun(1);
        RngTraceStart(true);
        g_after_tick.clear();
        g_index = 0;
        g_phase = Phase::kReplay;
        Log("SYNCTEST: replaying");
    } else if (g_phase == Phase::kReplay && g_index == kSyncTicks) {
        g_phase = Phase::kIdle;
        RngTraceStop();
        WatchStopAndReport();
        int first_diff = ReportFields();
        InputCounts inputs = TakeInputCounts();
        Log("SYNCTEST: button reads: %d had no recorded value, %d live values were overruled by the recording",
            inputs.unrecorded, inputs.overruled);
        RngTraceCompare();
        CompareEndState();
        if (first_diff < 0 && g_first_rng_diff < 0)
            Log("SYNCTEST: PASS: the fight was identical in both runs on all %d ticks", kSyncTicks);
        else
            Log("SYNCTEST: DIFFERENT: the fight first differs on tick %d, battle RNG on tick %d (-1 = never)",
                first_diff, g_first_rng_diff);
        return;
    }
    if (g_phase == Phase::kRecord) InputsRecord(g_inputs[g_index]);
    if (g_phase == Phase::kReplay) InputsReplay(g_inputs[g_index]);
    WatchTick(g_index, true);
    RngTraceTick(g_index, true);
}

void SyncTestAfterTick() {
    if (g_phase == Phase::kIdle) return;
    InputsLive();
    WatchTick(g_index, false);
    RngTraceTick(g_index, false);
    uint8_t* recorded = g_samples.data() + g_fight.Size() * g_index;
    if (g_phase == Phase::kRecord) {
        g_fight.Take(recorded);
    } else {
        std::vector<uint8_t> now(g_fight.Size());
        g_fight.Take(now.data());
        if (std::memcmp(now.data(), recorded, 20) != 0 && g_first_rng_diff < 0) g_first_rng_diff = g_index;
        CountDifferences(recorded, now.data());
    }
    g_after_tick.resize(g_fight.Size());
    g_fight.Take(g_after_tick.data());
    ++g_index;
}

}  // namespace bsr

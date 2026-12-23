#include "rng_trace.h"

#include <windows.h>

#include <MinHook.h>

#include <algorithm>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "addresses.h"
#include "log.h"
#include "pointer.h"
#include "stack.h"

namespace bsr {
namespace {

constexpr size_t kMaxDraws = 400000;

struct Draw {
    int tick;
    bool inside;    // during the game tick, as opposed to interpolation and drawing
    uint32_t self;  // which generator
    uint32_t callers[kCallers];
};

std::vector<Draw> g_draws[2];
int g_run = -1;  // -1 = not recording
int g_tick = 0;
bool g_inside = false;
DWORD g_thread = 0;
volatile LONG g_other_threads = 0;

uint32_t(__thiscall* g_next)(void*);
float(__thiscall* g_float24)(void*);
float(__thiscall* g_float2c)(void*);
float(__thiscall* g_float30)(void*);

void Record(void* self, void* frame) {
    if (g_run < 0) return;
    if (GetCurrentThreadId() != g_thread) {
        InterlockedIncrement(&g_other_threads);
        return;
    }
    auto& draws = g_draws[g_run];
    if (draws.size() >= kMaxDraws) return;
    Draw draw{g_tick, g_inside, uint32_t(uintptr_t(self)), {}};
    WalkStack(uint32_t(uintptr_t(frame)), draw.callers);
    draws.push_back(draw);
}

auto __thiscall NextHook(void* self) -> uint32_t { Record(self, __builtin_frame_address(0)); return g_next(self); }
auto __thiscall Float24Hook(void* self) -> float { Record(self, __builtin_frame_address(0)); return g_float24(self); }
auto __thiscall Float2cHook(void* self) -> float { Record(self, __builtin_frame_address(0)); return g_float2c(self); }
auto __thiscall Float30Hook(void* self) -> float { Record(self, __builtin_frame_address(0)); return g_float30(self); }

auto GeneratorName(uint32_t self) -> std::string {
    if (self == Rva(addr::kRngA)) return "A";
    if (self == Rva(addr::kRngB)) return "B";
    char name[24];
    snprintf(name, sizeof(name), "other@%#x", self);
    return name;
}

auto Same(const Draw& left, const Draw& right) -> bool {
    return left.tick == right.tick && std::equal(left.callers, left.callers + kCallers, right.callers);
}

void CompareGenerator(uint32_t self) {
    std::vector<const Draw*> inside[2];
    size_t outside[2] = {};
    std::map<std::string, int> outside_callers;
    for (int run = 0; run < 2; ++run)
        for (auto& draw : g_draws[run]) {
            if (draw.self != self) continue;
            if (draw.inside) { inside[run].push_back(&draw); continue; }
            ++outside[run];
            ++outside_callers[StackText(draw.callers)];
        }
    std::string name = GeneratorName(self);
    Log("SYNCTEST: RNG %s: draws inside ticks %zu / %zu, outside ticks %zu / %zu (first run / replay)",
        name.c_str(), inside[0].size(), inside[1].size(), outside[0], outside[1]);
    int shown = 0;
    for (auto& [callers, count] : outside_callers)
        if (++shown <= 5) Log("    outside a tick, %d times: %s", count, callers.c_str());
    size_t shorter = std::min(inside[0].size(), inside[1].size()), differing = 0;
    while (differing < shorter && Same(*inside[0][differing], *inside[1][differing])) ++differing;
    if (differing == inside[0].size() && differing == inside[1].size()) {
        Log("    inside ticks: same draws by the same code in both runs");
        return;
    }
    Log("    inside ticks: draw %zu is the first to differ", differing);
    for (int run = 0; run < 2; ++run)
        for (size_t k = differing ? differing - 1 : 0; k < std::min(inside[run].size(), differing + 3); ++k)
            Log("      %s draw %zu, tick %d: %s", run ? "replay   " : "first run", k, inside[run][k]->tick,
                StackText(inside[run][k]->callers).c_str());
}

template <typename T>
auto Hook(uint32_t rva, T detour, T* orig) -> bool {
    void* target = AsPointer<void*>(Rva(rva));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(orig));
    if (status == MH_OK) status = MH_EnableHook(target);
    if (status != MH_OK) Log("rng trace: hook at %#x failed: %s", rva, MH_StatusToString(status));
    return status == MH_OK;
}

}  // namespace

auto RngTraceInit() -> bool {
    return Hook(addr::kRngNext, &NextHook, &g_next) && Hook(addr::kRngFloat24, &Float24Hook, &g_float24) &&
           Hook(addr::kRngFloat2C, &Float2cHook, &g_float2c) &&
           Hook(addr::kRngFloat30, &Float30Hook, &g_float30);
}

void RngTraceStart(bool replay) {
    g_thread = GetCurrentThreadId();
    g_draws[replay].clear();
    g_draws[replay].reserve(65536);
    if (!replay) g_other_threads = 0;
    g_run = replay;
}

void RngTraceStop() { g_run = -1; }

void RngTraceTick(int tick, bool inside) {
    g_tick = tick;
    g_inside = inside;
}

void RngTraceCompare() {
    std::map<uint32_t, int> generators;
    for (auto& run : g_draws)
        for (auto& draw : run) ++generators[draw.self];
    if (g_other_threads) Log("SYNCTEST: %ld random draws came from other threads", g_other_threads);
    // The two global generators always, then the busiest of the rest.
    CompareGenerator(Rva(addr::kRngA));
    CompareGenerator(Rva(addr::kRngB));
    generators.erase(Rva(addr::kRngA));
    generators.erase(Rva(addr::kRngB));
    std::vector<std::pair<int, uint32_t>> rest;
    for (auto& [self, count] : generators) rest.push_back({count, self});
    std::sort(rest.rbegin(), rest.rend());
    if (!rest.empty()) Log("SYNCTEST: %zu other generators in use", rest.size());
    for (size_t i = 0; i < rest.size() && i < 4; ++i) CompareGenerator(rest[i].second);
}

}  // namespace bsr

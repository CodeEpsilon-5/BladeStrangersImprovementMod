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
    Draw d{g_tick, g_inside, uint32_t(uintptr_t(self)), {}};
    WalkStack(uint32_t(uintptr_t(frame)), d.callers);
    draws.push_back(d);
}

uint32_t __thiscall NextHook(void* self) { Record(self, __builtin_frame_address(0)); return g_next(self); }
float __thiscall Float24Hook(void* self) { Record(self, __builtin_frame_address(0)); return g_float24(self); }
float __thiscall Float2cHook(void* self) { Record(self, __builtin_frame_address(0)); return g_float2c(self); }
float __thiscall Float30Hook(void* self) { Record(self, __builtin_frame_address(0)); return g_float30(self); }

std::string GeneratorName(uint32_t self) {
    if (self == Rva(addr::kRngA)) return "A";
    if (self == Rva(addr::kRngB)) return "B";
    char s[24];
    snprintf(s, sizeof(s), "other@%#x", self);
    return s;
}

bool Same(const Draw& a, const Draw& b) {
    return a.tick == b.tick && std::equal(a.callers, a.callers + kCallers, b.callers);
}

void CompareGenerator(uint32_t self) {
    std::vector<const Draw*> in[2];
    size_t outside[2] = {};
    std::map<std::string, int> outside_callers;
    for (int r = 0; r < 2; ++r)
        for (auto& d : g_draws[r]) {
            if (d.self != self) continue;
            if (d.inside) { in[r].push_back(&d); continue; }
            ++outside[r];
            ++outside_callers[StackText(d.callers)];
        }
    std::string name = GeneratorName(self);
    Log("SYNCTEST: RNG %s: draws inside ticks %zu / %zu, outside ticks %zu / %zu (first run / replay)",
        name.c_str(), in[0].size(), in[1].size(), outside[0], outside[1]);
    int shown = 0;
    for (auto& [callers, n] : outside_callers)
        if (++shown <= 5) Log("    outside a tick, %d times: %s", n, callers.c_str());
    size_t n = std::min(in[0].size(), in[1].size()), i = 0;
    while (i < n && Same(*in[0][i], *in[1][i])) ++i;
    if (i == in[0].size() && i == in[1].size()) {
        Log("    inside ticks: same draws by the same code in both runs");
        return;
    }
    Log("    inside ticks: draw %zu is the first to differ", i);
    for (int r = 0; r < 2; ++r)
        for (size_t k = i ? i - 1 : 0; k < std::min(in[r].size(), i + 3); ++k)
            Log("      %s draw %zu, tick %d: %s", r ? "replay   " : "first run", k, in[r][k]->tick,
                StackText(in[r][k]->callers).c_str());
}

template <typename T>
bool Hook(uint32_t rva, T detour, T* orig) {
    void* target = reinterpret_cast<void*>(Rva(rva));
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(orig));
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) Log("rng trace: hook at %#x failed: %s", rva, MH_StatusToString(s));
    return s == MH_OK;
}

}  // namespace

bool RngTraceInit() {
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
        for (auto& d : run) ++generators[d.self];
    if (g_other_threads) Log("SYNCTEST: %ld random draws came from other threads", g_other_threads);
    // The two global generators always, then the busiest of the rest.
    CompareGenerator(Rva(addr::kRngA));
    CompareGenerator(Rva(addr::kRngB));
    generators.erase(Rva(addr::kRngA));
    generators.erase(Rva(addr::kRngB));
    std::vector<std::pair<int, uint32_t>> rest;
    for (auto& [self, n] : generators) rest.push_back({n, self});
    std::sort(rest.rbegin(), rest.rend());
    if (!rest.empty()) Log("SYNCTEST: %zu other generators in use", rest.size());
    for (size_t i = 0; i < rest.size() && i < 4; ++i) CompareGenerator(rest[i].second);
}

}  // namespace bsr

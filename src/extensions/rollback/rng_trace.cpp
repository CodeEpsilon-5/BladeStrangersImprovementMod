#include "rng_trace.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <map>
#include <ranges>
#include <string>
#include <vector>

#include "addresses.h"
#include "hook.h"
#include "log.h"
#include "pointer.h"
#include "stack.h"

namespace bsr {
namespace {

constexpr size_t kNameSize = 24;
constexpr int kMostOutside = 5;         // in the log
constexpr size_t kUsualDraws = 65536;  // room for them from the start

constexpr size_t kMaxDraws = 400000;

struct Draw {
    int tick;
    bool inside;    // during the game tick, as opposed to interpolation and drawing
    uint32_t self;  // which generator
    std::array<uint32_t, kCallers> callers;
};

std::array<std::vector<Draw>, 2> g_draws;
int g_run = -1;  // -1 = not recording
int g_tick = 0;
bool g_inside = false;
DWORD g_thread = 0;
volatile LONG g_other_threads = 0;

uint32_t(__fastcall* g_next)(void* self, void* edx);
float(__fastcall* g_float24)(void* self, void* edx);
float(__fastcall* g_float2c)(void* self, void* edx);
float(__fastcall* g_float30)(void* self, void* edx);

void Record(void* self, void* frame) {
    if (g_run < 0) { return; }
    if (GetCurrentThreadId() != g_thread) {
        InterlockedIncrement(&g_other_threads);
        return;
    }
    auto& draws = g_draws[size_t(g_run)];
    if (draws.size() >= kMaxDraws) { return; }
    Draw draw{.tick = g_tick, .inside = g_inside, .self = uint32_t(uintptr_t(self)), .callers = {}};
    WalkStack(uint32_t(uintptr_t(frame)), draw.callers);
    draws.push_back(draw);
}

auto __fastcall NextHook(void* self, void* edx) -> uint32_t {
    Record(self, __builtin_frame_address(0));
    return g_next(self, edx);
}
auto __fastcall Float24Hook(void* self, void* edx) -> float {
    Record(self, __builtin_frame_address(0));
    return g_float24(self, edx);
}
auto __fastcall Float2cHook(void* self, void* edx) -> float {
    Record(self, __builtin_frame_address(0));
    return g_float2c(self, edx);
}
auto __fastcall Float30Hook(void* self, void* edx) -> float {
    Record(self, __builtin_frame_address(0));
    return g_float30(self, edx);
}

auto GeneratorName(uint32_t self) -> std::string {
    if (self == Rva(addr::kRngA)) { return "A"; }
    if (self == Rva(addr::kRngB)) { return "B"; }
    std::array<char, kNameSize> name;
    snprintf(name.data(), name.size(), "other@%#x", self);
    return name.data();
}

auto Same(const Draw& left, const Draw& right) -> bool {
    return left.tick == right.tick && left.callers == right.callers;
}

void CompareGenerator(uint32_t self) {
    std::array<std::vector<const Draw*>, 2> inside;
    std::array<size_t, 2> outside = {};
    std::map<std::string, int> outside_callers;
    for (size_t run = 0; run < inside.size(); ++run) {
        for (auto& draw : g_draws[run]) {
            if (draw.self != self) { continue; }
            if (draw.inside) { inside[run].push_back(&draw); continue; }
            ++outside[run];
            ++outside_callers[StackText(draw.callers)];
        }
    }
    std::string name = GeneratorName(self);
    Log("SYNCTEST: RNG %s: draws inside ticks %zu / %zu, outside ticks %zu / %zu (first run / replay)",
        name.c_str(), inside[0].size(), inside[1].size(), outside[0], outside[1]);
    int shown = 0;
    for (auto& [callers, count] : outside_callers) {
        if (++shown <= kMostOutside) { Log("    outside a tick, %d times: %s", count, callers.c_str()); }
    }
    size_t shorter = std::min(inside[0].size(), inside[1].size());
    size_t differing = 0;
    while (differing < shorter && Same(*inside[0][differing], *inside[1][differing])) { ++differing; }
    if (differing == inside[0].size() && differing == inside[1].size()) {
        Log("    inside ticks: same draws by the same code in both runs");
        return;
    }
    Log("    inside ticks: draw %zu is the first to differ", differing);
    for (size_t run = 0; run < inside.size(); ++run) {
        for (size_t k = differing != 0 ? differing - 1 : 0; k < std::min(inside[run].size(), differing + 3); ++k) {
            Log("      %s draw %zu, tick %d: %s", run != 0 ? "replay   " : "first run", k, inside[run][k]->tick,
                StackText(inside[run][k]->callers).c_str());
        }
    }
}

}  // namespace

auto RngTraceInit() -> bool {
    return HookGame(addr::kRngNext, &NextHook, &g_next, "rng trace (next)") && HookGame(addr::kRngFloat24, &Float24Hook, &g_float24, "rng trace (float 24)") &&
           HookGame(addr::kRngFloat2C, &Float2cHook, &g_float2c, "rng trace (float 2C)") &&
           HookGame(addr::kRngFloat30, &Float30Hook, &g_float30, "rng trace (float 30)");
}

void RngTraceStart(bool replay) {
    g_thread = GetCurrentThreadId();
    g_run = replay ? 1 : 0;
    std::vector<Draw>& draws = g_draws[size_t(g_run)];
    draws.clear();
    draws.reserve(kUsualDraws);
    if (!replay) { g_other_threads = 0; }
}

void RngTraceStop() { g_run = -1; }

void RngTraceTick(int tick, bool inside) {
    g_tick = tick;
    g_inside = inside;
}

void RngTraceCompare() {
    std::map<uint32_t, int> generators;
    for (auto& run : g_draws) {
        for (auto& draw : run) { ++generators[draw.self]; }
    }
    if (g_other_threads != 0) { Log("SYNCTEST: %ld random draws came from other threads", g_other_threads); }
    // The two global generators always, then the busiest of the rest.
    CompareGenerator(Rva(addr::kRngA));
    CompareGenerator(Rva(addr::kRngB));
    generators.erase(Rva(addr::kRngA));
    generators.erase(Rva(addr::kRngB));
    std::vector<std::pair<int, uint32_t>> rest;
    rest.reserve(generators.size());
    for (auto& [self, count] : generators) { rest.emplace_back(count, self); }
    std::ranges::sort(std::ranges::reverse_view(rest));
    if (!rest.empty()) { Log("SYNCTEST: %zu other generators in use", rest.size()); }
    for (size_t i = 0; i < rest.size() && i < 4; ++i) { CompareGenerator(rest[i].second); }
}

}  // namespace bsr

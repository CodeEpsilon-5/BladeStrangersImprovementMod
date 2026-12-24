#include "frame_times.h"

#include <GL/gl.h>

#include <cstdint>
#include <string>

#include "addresses.h"
#include "frame_times_sum.h"
#include "iat.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr double kMsPerSecond = 1000, kUsPerMs = 1000;
constexpr int kFirstFrames = 120;    // the first report comes sooner, also after the V-Sync option changed
constexpr int kFrames = 600;         // then one every so many frames, if they are slow
constexpr double kSlowFrameMs = 18;  // on average. A 60 Hz screen has 16.7
constexpr int kMostReports = 200;

decltype(&Sleep) g_real_sleep = nullptr;
decltype(&glFlush) g_real_flush = nullptr;

// All of this is only used on the thread that draws, which also runs the game's ticks.
DWORD g_thread = 0;
FrameParts g_frame;
FrameTimesSum g_sum;
double g_shown = 0;  // when the last frame had been shown
double g_drawn = 0;  // when the game was done with drawing this one
uint32_t g_pacing = 0, g_ticks = 0;
bool g_first_report = true;
int g_reports = 0;

auto Now() -> double {
    static const double per_ms = []() -> double {
        LARGE_INTEGER frequency;
        QueryPerformanceFrequency(&frequency);
        return static_cast<double>(frequency.QuadPart) / kMsPerSecond;
    }();
    LARGE_INTEGER counter;
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) / per_ms;
}

template <typename Value>
auto ReadApp(uintptr_t app, uint32_t offset) -> Value {
    return *AsPointer<const Value*>(app + offset);
}

// The game's sleeps all go through here. While it draws or waits, that is its frame timer.
void WINAPI SleepHook(DWORD milliseconds) {
    if (GetCurrentThreadId() != g_thread) {
        g_real_sleep(milliseconds);
        return;
    }
    const double start = Now();
    g_real_sleep(milliseconds);
    g_frame.timer += Now() - start;
    g_frame.timer_asked += milliseconds;
}

void WINAPI FlushHook() {
    const double start = Now();
    g_real_flush();
    if (GetCurrentThreadId() == g_thread) { g_frame.flush += Now() - start; }
}

auto PacingName(uint32_t pacing) -> const char* {
    switch (pacing) {
        case addr::kPacingVsync: return "V-Sync on";
        case addr::kPacingTimer: return "V-Sync off";
        default: return "V-Sync unknown";
    }
}

void Report() {
    const double length = g_sum.Average(&FrameParts::total);
    Log("frames: %s, %.1f fps, %.2f ms per frame: %.2f game timer (asked for %.2f), %.2f for %.2f ticks, %.2f drawing, "
        "%.2f glFlush, %.2f the mod's menu, %.2f showing it, %.2f other",
        PacingName(g_pacing), kMsPerSecond / length, length, g_sum.Average(&FrameParts::timer),
        g_sum.Average(&FrameParts::timer_asked), g_sum.Average(&FrameParts::update), g_sum.TicksPerFrame(),
        g_sum.Average(&FrameParts::drawing), g_sum.Average(&FrameParts::flush), g_sum.Average(&FrameParts::menu),
        g_sum.Average(&FrameParts::show), g_sum.AverageRest());
    std::string lengths;
    for (size_t i = 0; i < FrameTimesSum::kLimits.size(); ++i) {
        lengths += std::to_string(g_sum.Lengths()[i]) + " up to " + std::to_string(FrameTimesSum::kLimits[i]) + " ms, ";
    }
    Log("frames:   by length: %s%d longer", lengths.c_str(), g_sum.Lengths().back());
}

void EndFrame(double now) {
    const uintptr_t app = *AsPointer<const uint32_t*>(Rva(addr::kGameAppPtr));
    if (app == 0) { return; }
    const auto pacing = ReadApp<uint32_t>(app, addr::kAppPacing);
    const auto ticks = ReadApp<uint32_t>(app, addr::kAppTicks);
    if (pacing != g_pacing || g_shown == 0.0) {
        // This frame has some of both, so leave it out.
        g_pacing = pacing;
        g_sum = {};
        g_first_report = true;
    } else {
        g_frame.total = now - g_shown;
        g_frame.ticks = static_cast<int>(ticks - g_ticks);
        g_frame.update = ReadApp<float>(app, addr::kAppUpdateTime) / kUsPerMs;
        g_frame.drawing = ReadApp<float>(app, addr::kAppDrawTime) / kUsPerMs;
        g_sum.Add(g_frame);
    }
    g_ticks = ticks;
    if (g_sum.Frames() < (g_first_report ? kFirstFrames : kFrames)) { return; }
    if ((g_first_report || g_sum.Average(&FrameParts::total) >= kSlowFrameMs) && g_reports < kMostReports) {
        ++g_reports;
        Report();
    }
    g_first_report = false;
    g_sum = {};
}

}  // namespace

void FrameTimesInit() {
    if (!PatchIat(addr::kIatSleep, &SleepHook, &g_real_sleep) || !PatchIat(addr::kIatGlFlush, &FlushHook, &g_real_flush)) {
        Log("frames: could not install the hooks, so some of the times will be missing");
    }
}

void FrameTimesDrawn() {
    if (g_thread == 0) { g_thread = GetCurrentThreadId(); }
    g_drawn = Now();
}

auto FrameTimesShow(decltype(&SwapBuffers) swap, HDC device_context) -> BOOL {
    const double start = Now();
    const BOOL success = swap(device_context);
    const double now = Now();
    g_frame.menu = start - g_drawn;
    g_frame.show = now - start;
    EndFrame(now);
    g_frame = {};
    g_shown = now;
    return success;
}

}  // namespace bsr

// The display extension: the size of the game's window, whether it has a frame, and its monitor.
//
// The game draws straight into its window, at whatever size that has, so a larger window is also a higher
// resolution. It always starts at 1280x720 and forgets what the player dragged it to. Its own FullScreen option
// takes the frame away and covers the monitor, without changing the resolution of the screen.
//
// This only moves and resizes the window from outside, as a player does with the mouse, and the game adapts to it by
// itself. No function of the game is hooked or called.
#include <windows.h>

#include <array>
#include <cstdint>
#include <vector>

#include "addresses.h"
#include "bsim_extension.h"
#include "display_version.h"
#include "log.h"
#include "match_session.h"
#include "pointer.h"
#include "window_place.h"

namespace bsr {
namespace {

const BsimCore* g_core = nullptr;

// What the player chose. All of this is only used on the game's thread.
int32_t g_size = kKeepSize;
int32_t g_monitor = 0;
bool g_borderless = false;

bool g_pending = false;  // something changed that the window doesn't have yet
HWND g_window = nullptr;
bool g_fullscreen = false;
Size g_inner = {};  // of the window, before the game last covered the monitor

// The outer one of the game's two windows, or null while there is none. The inner one follows its size.
auto GameWindow() -> HWND {
    const uintptr_t object = *AsPointer<const uint32_t*>(Rva(addr::kOuterWindowPtr));
    if (object == 0) {
        return nullptr;
    }
    HWND window = *AsPointer<const HWND*>(object + addr::kWindowHandle);
    return IsWindow(window) != 0 ? window : nullptr;
}

// Whether the game's own FullScreen option is on.
auto GameFullscreen() -> bool {
    const uintptr_t app = *AsPointer<const uint32_t*>(Rva(addr::kGameAppPtr));
    if (app == 0) {
        return false;
    }
    const uintptr_t display = *AsPointer<const uint32_t*>(app + addr::kAppDisplay);
    return display != 0 && *AsPointer<const uint8_t*>(display + addr::kDisplayFullscreen) != 0;
}

auto ToArea(const RECT& rect) -> Area {
    return {.left = rect.left, .top = rect.top, .right = rect.right, .bottom = rect.bottom};
}

auto ClientSize(HWND window) -> Size {
    RECT client = {};
    GetClientRect(window, &client);
    return ToArea(client).Extent();
}

auto ReadMonitor(HMONITOR handle) -> Monitor {
    MONITORINFO info = {};
    info.cbSize = sizeof(info);
    GetMonitorInfoW(handle, &info);
    return {
        .whole = ToArea(info.rcMonitor),
        .work = ToArea(info.rcWork),
        .main = (info.dwFlags & MONITORINFOF_PRIMARY) != 0,
    };
}

auto CALLBACK AddMonitor(HMONITOR handle, HDC /*unused*/, RECT* /*unused*/, LPARAM list) -> BOOL {
    AsPointer<std::vector<Monitor>*>(static_cast<uintptr_t>(list))->push_back(ReadMonitor(handle));
    return TRUE;
}

auto ChosenMonitor(HWND window) -> Monitor {
    std::vector<Monitor> monitors;
    EnumDisplayMonitors(nullptr, nullptr, &AddMonitor, reinterpret_cast<LPARAM>(&monitors));
    return PickMonitor(monitors, g_monitor, ReadMonitor(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST)));
}

void Place(HWND window, const Area& place) {
    const Size size = place.Extent();
    if (SetWindowPos(window, nullptr, place.left, place.top, size.width, size.height,
                     SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED) == 0) {
        Log("display: the window could not be moved (error %lu)", GetLastError());
    }
}

// The game's option already covers one monitor. All that is left is which one.
void PlaceFullscreen(HWND window) {
    if (g_monitor == 0) {
        return;
    }
    RECT now = {};
    GetWindowRect(window, &now);
    const Monitor monitor = ChosenMonitor(window);
    if (ToArea(now) != monitor.whole) {
        Place(window, monitor.whole);
        Log("display: full screen moved to monitor %d", static_cast<int>(g_monitor));
    }
}

void PlaceWindowed(HWND window) {
    const auto old_style = static_cast<DWORD>(GetWindowLongW(window, GWL_STYLE));
    constexpr DWORD kFrame = WS_OVERLAPPEDWINDOW;
    constexpr DWORD kPopup = WS_POPUP;
    constexpr DWORD kMaximized = WS_MAXIMIZE;
    const DWORD style = g_borderless ? (old_style & ~kFrame) | kPopup : (old_style & ~kPopup) | kFrame;
    if (style == old_style && g_size == kKeepSize && g_monitor == 0) {
        return;  // nothing that the game doesn't do by itself
    }
    if (IsZoomed(window) != 0) {
        ShowWindow(window, SW_RESTORE);
    }
    const Monitor monitor = ChosenMonitor(window);
    RECT frame = {};
    AdjustWindowRectEx(&frame, style, FALSE, static_cast<DWORD>(GetWindowLongW(window, GWL_EXSTYLE)));
    const Size around = ToArea(frame).Extent();
    const Area area = g_borderless ? monitor.whole : monitor.work;
    const Size room = area.Extent();
    const Size inner = InnerSize({.size = g_size, .borderless = g_borderless, .now = g_inner},
                                 {.width = room.width - around.width, .height = room.height - around.height});
    if (inner.width <= 0 || inner.height <= 0) {
        Log("display: there is no room for the window on this monitor");
        return;
    }
    if (style != old_style) {
        SetWindowLongW(window, GWL_STYLE, static_cast<LONG>(style & ~kMaximized));
    }
    Place(window, Centered({.width = inner.width + around.width, .height = inner.height + around.height}, area));
    const Size now = ClientSize(window);
    Log("display: window %dx%d, %s, on a monitor with %dx%d", now.width, now.height,
        g_borderless ? "borderless" : "with a frame", monitor.whole.Extent().width, monitor.whole.Extent().height);
}

void Update() {
    // The game reacts to a new size with changes to its own memory, which a rollback could take back.
    if (OnlineSession()) {
        return;
    }
    HWND window = GameWindow();
    if (window == nullptr) {
        return;
    }
    if (IsWindowVisible(window) == 0 || IsIconic(window) != 0) {
        return;
    }
    const bool fullscreen = GameFullscreen();
    // When the game stops covering the monitor, it puts the frame back inside the old size of the window. Without
    // the one from before, a borderless window would shrink each time.
    if (!fullscreen && (g_inner == Size{} || !g_fullscreen)) {
        g_inner = ClientSize(window);
    }
    if (window != g_window || fullscreen != g_fullscreen) {
        g_window = window;
        g_fullscreen = fullscreen;
        g_pending = true;  // the game has just put its own size and frame back
    }
    if (!g_pending) {
        return;
    }
    g_pending = false;
    if (fullscreen) {
        PlaceFullscreen(window);
    } else {
        PlaceWindowed(window);
    }
}

void __cdecl AroundTick(uintptr_t /*app*/, void(__cdecl* run_tick)()) {
    Update();
    run_tick();
}

void __cdecl SetSize(int32_t value) {
    g_size = value;
    g_pending = true;
}
void __cdecl SetMonitor(int32_t value) {
    g_monitor = value;
    g_pending = true;
}
void __cdecl SetBorderless(int32_t value) {
    g_borderless = value != 0;
    g_pending = true;
}

// Counts only at the start, before the game has a window. Windows doesn't let a program take it back.
void __cdecl SetSharp(int32_t value) {
    static bool started = false;
    if (!started && value != 0) {
        Log("display: %s", SetProcessDPIAware() != 0 ? "Windows doesn't scale the picture"
                                                     : "Windows may still scale the picture");
    }
    started = true;
}

constexpr auto kSizeNames = std::to_array<const char*>(
    {"As it is", "1280 x 720", "1600 x 900", "1920 x 1080", "2560 x 1440", "3840 x 2160", "As large as the monitor"});
static_assert(kSizeNames.size() == kLargestSize + 1);
constexpr auto kMonitorNames = std::to_array<const char*>(
    {"The one it is on", "Main monitor", "Second monitor", "Third monitor", "Fourth monitor"});

constexpr auto kSettings = std::to_array<BsimSetting>({
    {.key = "size",
     .label = "Window size",
     .note = "Also the resolution. Smaller if it doesn't fit.",
     .format = "%d",
     .lowest = 0,
     .highest = kLargestSize,
     .standard = kKeepSize,
     .set = &SetSize,
    },
    {.key = "borderless",
     .label = "Borderless window",
     .note = "FullScreen in the game's options has no frame either.",
     .format = nullptr,
     .lowest = 0,
     .highest = 1,
     .standard = 0,
     .set = &SetBorderless,
    },
    {.key = "monitor",
     .label = "Monitor",
     .note = "Also for the game's FullScreen option.",
     .format = "%d",
     .lowest = 0,
     .highest = static_cast<int32_t>(kMonitorNames.size()) - 1,
     .standard = 0,
     .set = &SetMonitor,
    },
    {.key = "sharp",
     .label = "Don't let Windows enlarge the picture",
     .note = "For a Windows scale above 100%. From the next start.",
     .format = nullptr,
     .lowest = 0,
     .highest = 1,
     .standard = 0,
     .set = &SetSharp,
    },
});
constexpr auto kChoices = std::to_array<BsimChoices>({
    {.key = "size", .names = kSizeNames.data(), .name_count = kSizeNames.size()},
    {.key = "monitor", .names = kMonitorNames.data(), .name_count = kMonitorNames.size()},
});

BsimExtension g_extension = {};

}  // namespace

void LogLine(const char* text) { g_core->log(text); }

}  // namespace bsr

// kRestart, because "sharp" can't be undone. The other settings work while the game runs.
extern "C" __declspec(dllexport) constexpr BsimDeclaration BsimExtensionDeclaration = {
    .size = sizeof(BsimDeclaration),
    .interface_version = kBsimInterface,
    .network_version = 0,
    .gameplay = BsimGameplay::kUnchanged,
    .switching = BsimSwitching::kRestart,
    .id = BsimText<kBsimIdSize>("display"),
    .version = BsimText<kBsimVersionSize>(bsr::kDisplayVersion),
};

extern "C" __declspec(dllexport) auto __cdecl BsimLoad(const BsimCore* core) -> const BsimExtension* {
    bsr::g_core = core;
    bsr::g_extension.size = sizeof(bsr::g_extension);
    bsr::g_extension.working = 1;
    bsr::g_extension.tab = "Display";
    bsr::g_extension.settings = bsr::kSettings.data();
    bsr::g_extension.setting_count = bsr::kSettings.size();
    bsr::g_extension.around_tick = &bsr::AroundTick;
    bsr::g_extension.choices = bsr::kChoices.data();
    bsr::g_extension.choice_count = bsr::kChoices.size();
    return &bsr::g_extension;
}

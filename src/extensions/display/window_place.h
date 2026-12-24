#pragma once
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bsr {

// Where the window goes. Only numbers, so that tests/window_place_test.cpp can check it without Windows.
struct Size {
    int width, height;
    auto operator==(const Size&) const -> bool = default;
};
struct Area {
    int left, top, right, bottom;
    [[nodiscard]] auto Extent() const -> Size { return {.width = right - left, .height = bottom - top}; }
    auto operator==(const Area&) const -> bool = default;
};

// The choices of the setting "size", by their number in the ini. Don't change what a number means.
constexpr int32_t kKeepSize = 0;
constexpr auto kSizes = std::to_array<Size>({
    {.width = 1280, .height = 720},
    {.width = 1600, .height = 900},
    {.width = 1920, .height = 1080},
    {.width = 2560, .height = 1440},
    {.width = 3840, .height = 2160},
});
constexpr int32_t kLargestSize = static_cast<int32_t>(kSizes.size()) + 1;  // as large as the monitor allows

// The game's picture is always 16:9. The largest one that fits.
inline auto LargestPicture(Size room) -> Size {
    constexpr int kWide = 16;
    constexpr int kHigh = 9;
    const int step = std::min(room.width / kWide, room.height / kHigh);
    return {.width = step * kWide, .height = step * kHigh};
}

struct Wish {
    int32_t size;  // the setting
    bool borderless;
    Size now;  // of the inside
};

// How large the inside of the window becomes. `room` is what fits on the monitor without the frame.
inline auto InnerSize(const Wish& wish, Size room) -> Size {
    if (wish.size == kLargestSize) {
        // Without a frame, the window covers the monitor, and the game adds black bars if that isn't 16:9.
        return wish.borderless ? room : LargestPicture(room);
    }
    const Size wanted = wish.size == kKeepSize ? wish.now : kSizes.at(static_cast<size_t>(wish.size - 1));
    const bool fits = wanted.width <= room.width && wanted.height <= room.height;
    return fits ? wanted : LargestPicture(room);
}

struct Monitor {
    Area whole;
    Area work;  // without the taskbar
    bool main;
};

// The setting "monitor": 0 is the one that the window is on, then the main one, then the others from left to right.
// One that isn't there (any more) counts as 0.
inline auto PickMonitor(std::vector<Monitor> monitors, int32_t choice, const Monitor& current) -> Monitor {
    std::ranges::sort(monitors, [](const Monitor& one, const Monitor& other) -> bool {
        return one.main != other.main ? one.main : one.whole.left < other.whole.left;
    });
    const auto index = static_cast<size_t>(choice);
    return index > 0 && index <= monitors.size() ? monitors[index - 1] : current;
}

inline auto Centered(Size size, Area area) -> Area {
    const Size room = area.Extent();
    const int left = area.left + ((room.width - size.width) / 2);
    const int top = area.top + ((room.height - size.height) / 2);
    return {.left = left, .top = top, .right = left + size.width, .bottom = top + size.height};
}

}  // namespace bsr

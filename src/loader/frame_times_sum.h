#pragma once
#include <array>
#include <cstddef>

// Adds up where the time of the drawn frames went. No Windows here, so that it can be tested on its own.
namespace bsr {

// One drawn frame, from the end of showing the last one to the end of showing this one. All times in ms.
struct FrameParts {
    double total = 0;
    double timer = 0, timer_asked = 0;  // the game's own wait: how long it took, and how long it should have taken
    double update = 0;                  // the game's ticks, with the mod's work around them
    double drawing = 0;                 // the game's drawing, up to glFlush
    double flush = 0;                   // glFlush
    double menu = 0;                    // the mod's menu and texts
    double show = 0;                    // SwapBuffers
    int ticks = 0;
};

class FrameTimesSum {
public:
    // Frames by their length: up to each of these many ms, and the longer ones. One, two and three pictures of a
    // 60 Hz screen are 16.7, 33.3 and 50 ms.
    static constexpr std::array<int, 6> kLimits = {15, 18, 21, 24, 27, 35};
    static constexpr double kPause = 250;  // longer: loading, not a slow frame

    void Add(const FrameParts& frame) {
        if (frame.total >= kPause) { return; }
        ++frames_;
        sum_.total += frame.total;
        sum_.timer += frame.timer;
        sum_.timer_asked += frame.timer_asked;
        sum_.update += frame.update;
        sum_.drawing += frame.drawing;
        sum_.flush += frame.flush;
        sum_.menu += frame.menu;
        sum_.show += frame.show;
        sum_.ticks += frame.ticks;
        size_t length = 0;
        while (length < kLimits.size() && frame.total > kLimits[length]) { ++length; }
        ++lengths_[length];
    }

    [[nodiscard]] auto Frames() const -> int { return frames_; }
    [[nodiscard]] auto Lengths() const -> const std::array<int, kLimits.size() + 1>& { return lengths_; }
    [[nodiscard]] auto TicksPerFrame() const -> double { return frames_ == 0 ? 0 : static_cast<double>(sum_.ticks) / frames_; }
    // The average of one part, for example Average(&FrameParts::show).
    [[nodiscard]] auto Average(double FrameParts::* part) const -> double {
        return frames_ == 0 ? 0 : sum_.*part / frames_;
    }
    // What none of the parts explains.
    [[nodiscard]] auto AverageRest() const -> double {
        const double known = sum_.timer + sum_.update + sum_.drawing + sum_.flush + sum_.menu + sum_.show;
        return frames_ == 0 ? 0 : (sum_.total - known) / frames_;
    }

private:
    int frames_ = 0;
    FrameParts sum_;
    std::array<int, kLimits.size() + 1> lengths_ = {};
};

}  // namespace bsr

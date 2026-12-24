#include "../src/loader/frame_times_sum.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

using bsr::FrameParts;
using bsr::FrameTimesSum;
#define CHECK(x) do { if (!(x)) { printf("line %d: %s\n", __LINE__, #x); exit(1); } } while (0)
bool Near(double a, double b) { return std::fabs(a - b) < 1e-9; }

FrameParts Frame(double total, int ticks = 1) {
    FrameParts frame;
    frame.total = total;
    frame.ticks = ticks;
    return frame;
}

int main() {
    {  // nothing yet
        FrameTimesSum s;
        CHECK(s.Frames() == 0 && s.Average(&FrameParts::total) == 0 && s.AverageRest() == 0 && s.TicksPerFrame() == 0);
    }
    {  // averages, and the part that nothing explains
        FrameTimesSum s;
        FrameParts a = Frame(24, 2);
        a.timer = 1; a.timer_asked = 0.5; a.update = 2; a.drawing = 3; a.flush = 0.5; a.menu = 0.5; a.show = 15;
        s.Add(a);
        s.Add(Frame(16));
        CHECK(s.Frames() == 2 && Near(s.Average(&FrameParts::total), 20) && Near(s.TicksPerFrame(), 1.5));
        CHECK(Near(s.Average(&FrameParts::show), 7.5) && Near(s.Average(&FrameParts::timer_asked), 0.25));
        CHECK(Near(s.AverageRest(), (2 + 16) / 2.0));  // the asked time isn't a part of its own
    }
    {  // lengths, with the limits themselves in the shorter group
        FrameTimesSum s;
        for (double ms : {1.0, 15.0, 15.1, 18.0, 21.0, 24.0, 27.0, 35.0, 35.1, 249.0}) s.Add(Frame(ms));
        const auto& n = s.Lengths();
        CHECK(n[0] == 2 && n[1] == 2 && n[2] == 1 && n[3] == 1 && n[4] == 1 && n[5] == 1 && n[6] == 2);
    }
    {  // loading isn't a slow frame
        FrameTimesSum s;
        s.Add(Frame(250));
        s.Add(Frame(2000));
        CHECK(s.Frames() == 0 && s.Lengths()[6] == 0);
    }
    puts("PASS");
}

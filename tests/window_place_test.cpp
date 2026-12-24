// Where the display extension puts the window. Runs on Linux:
//   g++ -std=c++20 -Isrc/extensions/display tests/window_place_test.cpp -o /tmp/bsim_test && /tmp/bsim_test
#include <cstdio>

#include "window_place.h"

using namespace bsr;

int g_failed = 0;
#define CHECK(x) \
    do { if (!(x)) { printf("line %d: %s is wrong\n", __LINE__, #x); ++g_failed; } } while (0)

int main() {
    const Size full_hd = {1920, 1080}, start = {1280, 720};
    // A size that fits is kept.
    CHECK((InnerSize({2, false, start}, full_hd) == Size{1600, 900}));
    CHECK(InnerSize({3, true, start}, full_hd) == full_hd);
    CHECK((InnerSize({kKeepSize, false, {1000, 700}}, full_hd) == Size{1000, 700}));
    // One that doesn't becomes the largest 16:9 that does.
    CHECK((InnerSize({3, false, start}, {1904, 1001}) == Size{1776, 999}));
    CHECK((InnerSize({5, true, start}, full_hd) == full_hd));
    CHECK((InnerSize({kKeepSize, true, {3000, 700}}, full_hd) == full_hd));
    // The largest: the whole monitor without a frame, else 16:9.
    CHECK((InnerSize({kLargestSize, true, start}, {3440, 1440}) == Size{3440, 1440}));
    CHECK((InnerSize({kLargestSize, false, start}, {3440, 1440}) == Size{2560, 1440}));
    CHECK((InnerSize({kLargestSize, false, start}, {1280, 800}) == Size{1280, 720}));
    // In the middle, also on a monitor left of the main one, and if it is too large.
    CHECK((Centered({1600, 900}, {0, 0, 1920, 1080}) == Area{160, 90, 1760, 990}));
    CHECK((Centered({1600, 900}, {-1920, 100, 0, 1180}) == Area{-1760, 190, -160, 1090}));
    CHECK((Centered({1920, 1080}, {0, 0, 1920, 1080}) == Area{0, 0, 1920, 1080}));
    // The main monitor first, then from left to right.
    const auto monitor = [](int left, bool main) { return Monitor{{left, 0, left + 1920, 1080}, {left, 0, left + 1920, 1040}, main}; };
    const std::vector<Monitor> three = {monitor(1920, false), monitor(0, true), monitor(-1920, false)};
    const Monitor current = three[0];
    const int expected[] = {1920, 0, -1920, 1920, 1920};  // there is no fourth one
    for (int i = 0; i < 5; ++i) CHECK(PickMonitor(three, i, current).whole.left == expected[i]);
    CHECK(PickMonitor({}, 1, current).whole.left == 1920);
    puts(g_failed ? "FAILED" : "PASS");
    return g_failed != 0;
}

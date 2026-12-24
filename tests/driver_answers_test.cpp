// The remembered answers against a pretend driver: whatever the game does in between, it must get the
// answer that the driver would give.
#include "../src/extensions/drawing/driver_answers.h"

#include <array>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <random>
#include <string>

namespace {

void Check(bool right, const char* what) {
    if (!right) {
        std::printf("WRONG: %s\n", what);
        std::exit(1);
    }
}

void TestLocations(std::mt19937& random) {
    const std::array<std::string, 4> names = {"position", "color", "", "a_name_that_is_longer_than_the_others"};
    bsr::ShaderLocations locations;
    std::map<uint32_t, int32_t> links;  // how often each program was linked: that moves its inputs
    int asked = 0;
    constexpr int kSteps = 100000;
    for (int i = 0; i < kSteps; ++i) {
        const uint32_t program = random() % 20;
        if (random() % 50 == 0) {
            ++links[program];
            locations.Forget(program);
        }
        const size_t name = random() % names.size();
        const int32_t driver = links[program] * 10 + int32_t(name) - 1;  // -1 is an answer too
        const std::string copy = names[name];                          // same text, other address
        Check(locations.Find(program, copy, [&] { ++asked; return driver; }) == driver, "shader location");
    }
    Check(asked < kSteps / 5, "the driver is asked too often");
}

void TestFramebuffers(std::mt19937& random) {
    bsr::CompleteFramebuffers framebuffers;
    std::map<uint32_t, bool> complete;
    uint32_t bound = 0;
    int remembered = 0;
    for (int i = 0; i < 100000; ++i) {
        const uint32_t some = random() % 8;
        switch (random() % 12) {
            case 0: complete[bound] = random() % 2; framebuffers.BoundChanged(); break;
            case 1: if (some) { complete[some] = false; framebuffers.Delete(some); if (bound == some) bound = 0; } break;
            case 2: complete[some] = random() % 2; framebuffers.ForgetComplete(); break;
            case 3: case 4: case 5: bound = some; framebuffers.Bind(some); break;
            default:
                if (framebuffers.BoundIsComplete()) {
                    ++remembered;
                    Check(bound != 0 && complete[bound], "framebuffer is not complete");
                } else if (complete[bound]) {
                    framebuffers.SetBoundComplete();
                }
        }
    }
    Check(remembered > 1000, "nothing was remembered");
}

}  // namespace

auto main() -> int {
    std::mt19937 random(1);
    TestLocations(random);
    TestFramebuffers(random);
    std::puts("PASS");
}

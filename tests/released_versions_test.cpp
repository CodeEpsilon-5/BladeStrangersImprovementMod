// Checks how the mod reads versions.txt of the latest release, also when it is damaged or hostile.
//   g++ -std=c++20 -Isrc/loader tests/released_versions_test.cpp -o test && ./test
#include "released_versions.h"

#include <cstdio>
#include <random>
#include <string>

using namespace bsr;

static int g_failed = 0;

static void Check(bool ok, const std::string& what) {
    if (ok) return;
    std::printf("FAILED: %s\n", what.c_str());
    ++g_failed;
}

int main() {
    const std::string first = "bsim-versions 1\n";
    const std::string good = first + "winmm 0.7.0\nrollback 0.5.2\nnew_one 1.0.0\n";
    const auto released = ParseReleasedVersions(good);
    Check(released && released->size() == 3 && (*released)[0].name == "winmm" && (*released)[1].version == Version{0, 5, 2}, "a good file");

    for (const char* text : {"", "1", "1.2", "1.2.", "1.2.3.", "1.2.3.4", ".1.2", "1..2", "-1.2.3", "+1.2.3", " 1.2.3", "1.2.3 ", "1.2.3\r",
                             "1.2.x", "0x1.2.3", "123456.0.0", "99999999999999999999.0.0", "1.2.3-rc.1", "%s.%n.1"})
        Check(!ParseVersion(text), std::string("version \"") + text + "\"");
    Check(ParseVersion("99999.0.10") == Version{99999, 0, 10}, "the biggest version");

    std::string many = first;
    for (int i = 0; i < 33; ++i) many += "part" + std::to_string(i) + " 1.0.0\n";
    const std::string bad[] = {"", "\n", "bsim-versions 1", first, "bsim-versions 2\nwinmm 1.0.0\n", "winmm 1.0.0\n", "<!DOCTYPE html>\n",
                               first + "winmm 1.0.0", first + "winmm\n", first + "winmm  1.0.0\n", first + "\n", first + " 1.0.0\n",
                               first + "WINMM 1.0.0\n", first + "win%s 1.0.0\n", first + "../x 1.0.0\n", first + "winmm 1.0.0\nwinmm 2.0.0\n",
                               first + "winmm 1.0.0\r\n", first + std::string("win\0mm 1.0.0\n", 13), first + std::string(33, 'a') + " 1.0.0\n",
                               first + "winmm 1.0.0\nvisit http://example.com now\n", many, first + std::string(5000, 'a')};
    for (const std::string& text : bad) Check(!ParseReleasedVersions(text), "should be refused: " + text.substr(0, 60));

    const auto old_parts = [&](const char* loader, const char* rollback) {
        const std::vector<PartVersion> installed = {{"winmm", *ParseVersion(loader)}, {"rollback", *ParseVersion(rollback)}, {"mine", {0, 0, 1}}};
        return FindOldParts({installed, *released});
    };
    Check(old_parts("0.7.0", "0.5.2").empty(), "the same versions");
    Check(old_parts("0.10.0", "0.6.0").empty(), "newer than the release");
    Check(old_parts("0.6.9", "0.5.2").size() == 1 && old_parts("0.6.9", "0.5.2")[0].name == "winmm", "an older winmm.dll");
    Check(old_parts("0.8.0", "0.5.1").size() == 1 && old_parts("0.8.0", "0.5.1")[0].name == "rollback", "an older rollback");

    // Damaged files: no crash (build with -fsanitize=address,undefined), and no names or numbers outside the limits.
    std::mt19937 random(1);
    for (int i = 0; i < 300000; ++i) {
        std::string text = good;
        for (uint32_t change = random() % 4 + 1; change > 0; --change) {
            const size_t at = random() % text.size();
            switch (random() % 3) {
                case 0: text[at] = char(random()); break;
                case 1: text.erase(at, random() % 8); break;
                default: text.insert(at, text.substr(random() % text.size(), random() % 20)); break;
            }
            if (text.empty()) text = "x";
        }
        if (const auto parts = ParseReleasedVersions(text))
            for (const PartVersion& part : *parts)
                Check(IsPartName(part.name) && std::ranges::all_of(part.version, [](uint32_t n) { return n <= 99999; }), "limits: " + text);
    }
    std::puts(g_failed == 0 ? "PASS" : "FAILED");
    return g_failed != 0;
}

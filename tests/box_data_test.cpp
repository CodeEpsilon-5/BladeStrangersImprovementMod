// Checks src/loader/box_data.h: a complete hitbox file passes, and one with a missing part doesn't.
// Given the game's chara.membody and the offsets and sizes of hitbox files in it, also
// checks those: box_data_test <chara.membody> <offset> <size> ...
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <vector>

#include "box_data.h"

using bsr::BoxData;

namespace {
int g_failures = 0;
#define CHECK(x) \
    do { if (!(x)) { printf("line %d: %s is wrong\n", __LINE__, #x); ++g_failures; } } while (0)

using Bytes = std::vector<uint8_t>;
void Put16(Bytes& data, size_t at, uint32_t value) {
    data[at] = uint8_t(value);
    data[at + 1] = uint8_t(value >> 8);
}
void Put32(Bytes& data, size_t at, uint32_t value) {
    Put16(data, at, value & 0xFFFF);
    Put16(data, at + 2, value >> 16);
}

// Two animations with one track each, and two tracks with one box each.
Bytes Small() {
    Bytes data(0x90);
    data[0] = 'R'; data[1] = 'B'; data[2] = 'O'; data[3] = 'X';
    Put32(data, 0x08, uint32_t(data.size()));
    Put32(data, 0x0C, 0x30);
    Put16(data, 0x1A, 2);
    Put16(data, 0x1C, 2);
    Put32(data, 0x20, 0x38);
    Put32(data, 0x24, 0x50);
    Put32(data, 0x28, 0x68);
    Put16(data, 0x30, 2);
    Put16(data, 0x34, 5);
    Put16(data, 0x36, 9);
    for (uint32_t i = 0; i < 2; ++i) {
        Put32(data, 0x38 + 4 * i, 0x40 + 8 * i);
        Put16(data, 0x40 + 8 * i, 1);
        Put16(data, 0x42 + 8 * i, 1);
        Put16(data, 0x44 + 8 * i, i);
        Put32(data, 0x50 + 4 * i, 0x58 + 8 * i);
        Put16(data, 0x5A + 8 * i, 1);
        Put16(data, 0x5C + 8 * i, i);
        Put32(data, 0x68 + 4 * i, 0x70 + 0x10 * i);
        Put32(data, 0x7C + 0x10 * i, 7);
    }
    return data;
}
}  // namespace

int main(int argc, char** argv) {
    const Bytes good = Small();
    const auto check = BoxData(good).Check();
    CHECK(!check.problem);
    CHECK(check.empty_from == 0x8D);

    for (size_t from : {0x04, 0x0C, 0x31, 0x38, 0x3C, 0x50, 0x54, 0x68, 0x6C}) {  // the rest never arrived
        Bytes cut = good;
        std::fill(cut.begin() + long(from), cut.end(), uint8_t(0));
        const auto result = BoxData(cut).Check();
        CHECK(result.problem);
        CHECK(result.empty_from <= from);
        CHECK(result.checksum != check.checksum);
    }
    Bytes wrong = good;
    Put16(wrong, 0x4C, 3);  // the second animation's track
    CHECK(BoxData(wrong).Check().problem && BoxData(wrong).Check().animation == 1);
    for (size_t size = 0; size < good.size(); ++size) CHECK(BoxData({good.data(), size}).Check().problem);
    // Whatever is in it, it must not read outside.
    std::srand(1);
    for (int i = 0; i < 200000; ++i) {
        Bytes noise = good;
        for (int k = 0; k < 4; ++k) noise[4 + size_t(std::rand()) % (noise.size() - 4)] = uint8_t(std::rand());
        (void)BoxData(noise).Check();
    }

    if (argc > 1) {
        std::ifstream file(argv[1], std::ios::binary);
        const Bytes all((std::istreambuf_iterator<char>(file)), {});
        for (int i = 2; i + 1 < argc; i += 2) {
            const size_t offset = std::strtoul(argv[i], nullptr, 0), size = std::strtoul(argv[i + 1], nullptr, 0);
            CHECK(offset + size <= all.size());
            const auto result = BoxData({all.data() + offset, size}).Check();
            printf("%#zx: %s, checksum %08x\n", offset, result.problem ? result.problem : "complete", result.checksum);
            CHECK(!result.problem);
        }
    }
    puts(g_failures ? "FAILED" : "PASS");
    return g_failures != 0;
}

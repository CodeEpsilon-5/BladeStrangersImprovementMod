// Compares CopyAround with a byte-by-byte reference on random holes.
// Build and run: g++ -std=c++17 -fsanitize=address,undefined tests/copy_around_test.cpp -o /tmp/t && /tmp/t
#include "../src/extensions/rollback/copy_around.h"

#include <cstdio>
#include <random>

int main() {
    std::mt19937 rng(1);
    for (int round = 0; round < 200000; ++round) {
        std::vector<uint8_t> mem(96), src(64), want;
        for (auto& b : mem) b = uint8_t(rng());
        for (auto& b : src) b = uint8_t(rng());
        uintptr_t base = reinterpret_cast<uintptr_t>(mem.data()), dst = base + 16;
        std::vector<bsr::Range> holes;
        for (int i = rng() % 6; i > 0; --i) holes.push_back({base + rng() % 90, uint32_t(1 + rng() % 24)});
        want = mem;
        for (size_t i = 0; i < src.size(); ++i) {
            bool hole = false;
            for (auto& h : holes) hole |= dst + i >= h.addr && dst + i < h.addr + h.size;
            if (!hole) want[16 + i] = src[i];
        }
        bsr::NormalizeRanges(holes);
        bsr::CopyAround(dst, src.data(), src.size(), holes);
        if (mem != want) { std::printf("FAILED in round %d\n", round); return 1; }
    }
    for (int round = 0; round < 20000; ++round) {
        std::vector<bsr::Range> runs;
        std::vector<bool> covered(400);
        const uint32_t gap = rng() % 10;
        for (int i = rng() % 30; i > 0; --i) {
            bsr::Range r{1000 + rng() % 370, uint32_t(1 + rng() % 30)};
            bsr::AddRun(runs, r, gap);
            for (uint32_t k = 0; k < r.size; ++k) covered[r.addr - 1000 + k] = true;
            bool ok = true;
            for (size_t k = 1; k < runs.size(); ++k) ok &= runs[k].addr > runs[k - 1].addr + runs[k - 1].size + gap;
            for (size_t k = 0; k < covered.size(); ++k) {
                bool in = false;
                for (auto& x : runs) in |= 1000 + k >= x.addr && 1000 + k < x.addr + x.size;
                ok &= in || !covered[k];
            }
            size_t before = runs.size();
            bsr::AddRun(runs, r, gap);  // again: nothing changes
            ok &= runs.size() == before;
            if (!ok) { std::printf("FAILED: runs, round %d\n", round); return 1; }
        }
    }
    std::puts("ok");
}

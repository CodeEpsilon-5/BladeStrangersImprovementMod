// Compares PageStore with a plain "copy everything on every save" model, on random writes.
// g++ -std=c++20 -g -O1 -fsanitize=address,undefined -Isrc/shared -Isrc/extensions/rollback tests/page_store_test.cpp && ./a.out
#include "page_store.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <set>

using namespace bsr;

#define CHECK(x) do { if (!(x)) { std::printf("FAILED line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

int main() {
    std::mt19937 rng(1);
    auto pick = [&](size_t n) { return size_t(rng() % n); };
    constexpr uint32_t kPages = 40;
    PageStore st;  // reused, as in the game: every round starts over with Reset
    for (int round = 0; round < 300; ++round) {
        st.Reset();
        CHECK(st.Saves() == 0 && st.PageCount() == 0);
        auto* mem = static_cast<uint8_t*>(std::aligned_alloc(kPageSize, 2 * kPages * kPageSize));
        for (size_t i = 0; i < 2 * kPages * kPageSize; ++i) mem[i] = uint8_t(rng());
        uintptr_t base[2] = {uintptr_t(mem), uintptr_t(mem) + kPages * kPageSize};
        std::set<uint32_t> tracked;  // over both regions
        for (int r = 0; r < 2; ++r) CHECK(st.AddRegion(base[r], kPages) == size_t(r));
        for (uint32_t p = 0; p < 2 * kPages; ++p)
            if (pick(4)) { st.Track(p / kPages, p % kPages); tracked.insert(p); }
        // A lock that must never be written.
        std::vector<Range> holes{{uintptr_t(mem) + pick(2 * kPages * kPageSize - 24), 24}};
        std::vector<std::vector<uint8_t>> model;
        std::set<uintptr_t> dirty;
        // As in the game: a load doesn't make the system forget which pages were written.
        auto dirty_list = [&](bool forget) {
            std::vector<uintptr_t> d(dirty.begin(), dirty.end());
            for (int i = 0; i < 3; ++i) d.push_back(uintptr_t(mem) + pick(2 * kPages) * kPageSize);  // false alarms
            if (forget) dirty.clear();
            return d;
        };
        for (int step = 0; step < 60; ++step) {
            for (size_t i = pick(30); i; --i) {
                size_t at = pick(2 * kPages * kPageSize);
                mem[at] = uint8_t(rng());
                dirty.insert((uintptr_t(mem) + at) & ~uintptr_t(kPageSize - 1));
            }
            size_t what = pick(11);
            if (what < 6 || model.empty()) {
                st.Save(dirty_list(true));
                model.emplace_back(mem, mem + 2 * kPages * kPageSize);
                if (model.size() > 8) { model.erase(model.begin()); st.Trim(8); }
                CHECK(st.Saves() == model.size());
            } else if (what < 9) {
                size_t back = pick(model.size());
                std::vector<uint8_t> before(mem, mem + 2 * kPages * kPageSize);
                CHECK(st.Rewind(back));
                model.resize(model.size() - back);
                st.AddDirty(dirty_list(pick(2) == 0));
                std::set<uint32_t> skipped;
                if (pick(3) == 0) {
                    uint32_t from = uint32_t(pick(2 * kPages)), to = std::min<uint32_t>(2 * kPages, from + uint32_t(pick(6)));
                    st.Skip(uintptr_t(mem) + from * kPageSize, uintptr_t(mem) + to * kPageSize);
                    for (; from < to; ++from) skipped.insert(from);
                }
                st.Apply(holes);
                auto& want = model.back();
                std::vector<uint8_t> expect = want;
                for (uint32_t p = 0; p < 2 * kPages; ++p)
                    if (!tracked.count(p) || skipped.count(p)) std::memcpy(&expect[p * kPageSize], &before[p * kPageSize], kPageSize);
                std::memcpy(&expect[holes[0].addr - uintptr_t(mem)], &before[holes[0].addr - uintptr_t(mem)], 24);
                CHECK(std::memcmp(mem, expect.data(), expect.size()) == 0);
                auto restored = [&](size_t c) { uint32_t p = uint32_t(c / kPageSize); return tracked.count(p) && !skipped.count(p); };
                for (int i = 0; i < 20; ++i) {
                    size_t n = 1 + pick(300), from = pick(expect.size() - n);
                    bool differs = false;  // in the 8-byte words that touch the range
                    for (size_t c = from & ~size_t(7); c < from + n; ++c)
                        differs |= (c | 7) >= from && restored(c) && want[c] != before[c];
                    for (size_t c = from + n; c & 7; ++c)
                        differs |= restored(c) && want[c] != before[c];
                    CHECK(st.Changed(uintptr_t(mem) + from, uint32_t(n)) == differs);
                }
                for (uint32_t p : skipped) dirty.insert(uintptr_t(mem) + p * kPageSize);
                // Hole bytes stay live, so their pages still differ from the save.
                dirty.insert(holes[0].addr & ~uintptr_t(kPageSize - 1));
                dirty.insert((holes[0].addr + 23) & ~uintptr_t(kPageSize - 1));
                uint8_t got[64];
                size_t at = pick(want.size() - 64);
                bool all = tracked.count(uint32_t(at / kPageSize)) && tracked.count(uint32_t((at + 63) / kPageSize));
                CHECK(st.Read(uintptr_t(mem) + at, got, 64) == all);
                if (all) CHECK(std::memcmp(got, &want[at], 64) == 0);
            } else if (what == 10) {
                if (model.size() > 2) {  // a save between others
                    size_t index = 1 + pick(model.size() - 2);
                    st.Drop(index);
                    model.erase(model.begin() + ptrdiff_t(index));
                }
                CHECK(st.Saves() == model.size());
            } else {
                // A page that starts to matter only now: no save has to know its older contents.
                uint32_t p = uint32_t(pick(2 * kPages));
                if (tracked.insert(p).second) {
                    st.Track(p / kPages, p % kPages);
                    for (auto& m : model) std::memcpy(&m[p * kPageSize], mem + p * kPageSize, kPageSize);
                }
            }
        }
        CHECK(!st.Rewind(st.Saves()));
        std::free(mem);
    }
    std::puts("ok");
}

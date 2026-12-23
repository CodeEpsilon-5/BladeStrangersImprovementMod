#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

namespace bsr {

struct Range {
    uintptr_t addr;
    uint32_t size;
};

// Sorts ranges by address and merges overlaps, as CopyAround requires.
inline void NormalizeRanges(std::vector<Range>& r) {
    std::sort(r.begin(), r.end(), [](const Range& x, const Range& y) { return x.addr < y.addr; });
    size_t n = 0;
    for (auto& x : r) {
        if (n && x.addr <= r[n - 1].addr + r[n - 1].size) {
            uintptr_t end = std::max(r[n - 1].addr + r[n - 1].size, x.addr + x.size);
            r[n - 1].size = uint32_t(end - r[n - 1].addr);
        } else {
            r[n++] = x;
        }
    }
    r.resize(n);
}

// Copies n bytes to dst without ever writing to the holes (sorted, not overlapping). Used
// for locks: other threads may be waiting on them during the copy, so even writing them
// back afterwards would lose the waiters.
inline void CopyAround(uintptr_t dst, const uint8_t* src, size_t n, const std::vector<Range>& holes) {
    uintptr_t cur = dst, end = dst + n;
    auto h = std::upper_bound(holes.begin(), holes.end(), dst,
                              [](uintptr_t v, const Range& r) { return v < r.addr + r.size; });
    for (; h != holes.end() && h->addr < end; ++h) {
        if (h->addr > cur) std::memcpy(reinterpret_cast<void*>(cur), src + (cur - dst), h->addr - cur);
        cur = std::max<uintptr_t>(cur, h->addr + h->size);
    }
    if (cur < end) std::memcpy(reinterpret_cast<void*>(cur), src + (cur - dst), end - cur);
}

// Adds a range to a sorted list, joining it with every range that is less than `gap` away.
inline void AddRun(std::vector<Range>& runs, Range r, uint32_t gap) {
    uintptr_t from = r.addr, to = r.addr + r.size;
    auto first = std::find_if(runs.begin(), runs.end(), [&](const Range& x) { return x.addr + x.size + gap >= from; });
    auto last = first;
    for (; last != runs.end() && last->addr <= to + gap; ++last) {
        from = std::min<uintptr_t>(from, last->addr);
        to = std::max<uintptr_t>(to, last->addr + last->size);
    }
    first = runs.erase(first, last);
    runs.insert(first, {from, uint32_t(to - from)});
}

}  // namespace bsr

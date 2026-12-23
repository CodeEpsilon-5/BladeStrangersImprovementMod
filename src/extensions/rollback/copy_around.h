#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "pointer.h"

namespace bsr {

struct Range {
    uintptr_t addr;
    uint32_t size;
};

// Sorts ranges by address and merges overlaps, as CopyAround requires.
inline void NormalizeRanges(std::vector<Range>& ranges) {
    std::sort(ranges.begin(), ranges.end(),
              [](const Range& left, const Range& right) { return left.addr < right.addr; });
    size_t count = 0;
    for (auto& range : ranges) {
        if (count && range.addr <= ranges[count - 1].addr + ranges[count - 1].size) {
            uintptr_t end = std::max(ranges[count - 1].addr + ranges[count - 1].size, range.addr + range.size);
            ranges[count - 1].size = uint32_t(end - ranges[count - 1].addr);
        } else {
            ranges[count++] = range;
        }
    }
    ranges.resize(count);
}

// Copies n bytes to dst without ever writing to the holes (sorted, not overlapping). Used
// for locks: other threads may be waiting on them during the copy, so even writing them
// back afterwards would lose the waiters.
inline void CopyAround(uintptr_t dst, const uint8_t* src, size_t n, const std::vector<Range>& holes) {
    uintptr_t cur = dst, end = dst + n;
    auto hole = std::upper_bound(holes.begin(), holes.end(), dst, [](uintptr_t address, const Range& range) {
        return address < range.addr + range.size;
    });
    for (; hole != holes.end() && hole->addr < end; ++hole) {
        if (hole->addr > cur) std::memcpy(AsPointer<void*>(cur), src + (cur - dst), hole->addr - cur);
        cur = std::max<uintptr_t>(cur, hole->addr + hole->size);
    }
    if (cur < end) std::memcpy(AsPointer<void*>(cur), src + (cur - dst), end - cur);
}

// Adds a range to a sorted list, joining it with every range that is less than `gap` away.
inline void AddRun(std::vector<Range>& runs, Range added, uint32_t gap) {
    uintptr_t from = added.addr, end = added.addr + added.size;
    auto first =
        std::find_if(runs.begin(), runs.end(), [&](const Range& run) { return run.addr + run.size + gap >= from; });
    auto last = first;
    for (; last != runs.end() && last->addr <= end + gap; ++last) {
        from = std::min<uintptr_t>(from, last->addr);
        end = std::max<uintptr_t>(end, last->addr + last->size);
    }
    first = runs.erase(first, last);
    runs.insert(first, {from, uint32_t(end - from)});
}

}  // namespace bsr

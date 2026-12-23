#pragma once
// Save states made of 4 KB pages, for rollback: many saves, each costing only what changed.
//
// It keeps one full copy of the tracked memory (the mirror) that always equals the newest
// save, plus for every older save the pages that changed after it, with their old contents.
// Going back k saves puts those old pages back into the mirror and then copies to live
// memory only the pages that differ. Knows nothing about Windows or the game.
#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <cstring>
#include <deque>
#include <memory>
#include <vector>

#include "copy_around.h"

namespace bsr {

constexpr uint32_t kPageSize = 4096;

class PageStore {
public:
    // Forgets everything, regions included.
    // Keeps its buffers: giving back and asking again for 200 MB takes longer than filling them.
    void Reset() {
        PageStore fresh;
        fresh.chunks_ = std::move(chunks_);
        fresh.spare_ = std::move(spare_);
        for (Undo& u : undo_) fresh.spare_.push_back(std::move(u));
        *this = std::move(fresh);
    }

    // Regions are page aligned and don't overlap. Returns the region's index.
    size_t AddRegion(uintptr_t base, uint32_t pages) {
        regions_.push_back({base, pages, std::vector<uint32_t>(pages, kNone)});
        return regions_.size() - 1;
    }

    // Starts tracking a page, taking its current contents as what every save holds for it.
    // For pages that meant nothing to the game before now.
    void Track(size_t region, uint32_t page) {
        Region& r = regions_[region];
        if (page >= r.pages || r.slot[page] != kNone) return;
        uint32_t slot = uint32_t(pages_.size());
        if (slot / kChunkPages == chunks_.size())
            chunks_.push_back(std::make_unique_for_overwrite<uint8_t[]>(size_t(kChunkPages) * kPageSize));
        r.slot[page] = slot;
        pages_.push_back({r.base + uintptr_t(page) * kPageSize, 0, 0});
        std::memcpy(Mirror(slot), reinterpret_cast<void*>(pages_[slot].addr), kPageSize);
    }
    bool Tracked(size_t region, uint32_t page) const {
        return page < regions_[region].pages && regions_[region].slot[page] != kNone;
    }

    // `dirty`: addresses of all pages that may have changed since the last Save or Load.
    // Pages that aren't tracked are ignored. Returns how many really changed.
    size_t Save(const std::vector<uintptr_t>& dirty) {
        if (saves_++ == 0) {  // the first save has no older one to go back to
            for (uintptr_t a : dirty)
                if (uint32_t s = SlotOf(a); s != kNone) std::memcpy(Mirror(s), reinterpret_cast<void*>(a), kPageSize);
            return dirty.size();
        }
        Undo u = TakeSpare();
        for (uintptr_t a : dirty) {
            uint32_t s = SlotOf(a);
            if (s == kNone) continue;
            auto* live = reinterpret_cast<const uint8_t*>(a);
            uint8_t* m = Mirror(s);
            if (std::memcmp(m, live, kPageSize) == 0) continue;
            u.slots.push_back(s);
            u.old.insert(u.old.end(), m, m + kPageSize);
            std::memcpy(m, live, kPageSize);
        }
        size_t n = u.slots.size();
        undo_.push_back(std::move(u));
        return n;
    }

    size_t Saves() const { return saves_; }

    // Drops the oldest saves until at most `keep` are left.
    void Trim(size_t keep) {
        while (saves_ > keep && saves_ > 1) {
            spare_.push_back(std::move(undo_.front()));
            undo_.pop_front();
            --saves_;
        }
    }

    // Makes the mirror equal the save `back` saves ago (0 = newest) and forgets newer ones.
    // Live memory is untouched until Apply.
    bool Rewind(size_t back) {
        if (back >= saves_) return false;
        ++stamp_;
        pending_.clear();
        for (; back; --back) {
            Undo& u = undo_.back();
            for (size_t i = 0; i < u.slots.size(); ++i) {
                std::memcpy(Mirror(u.slots[i]), &u.old[i * kPageSize], kPageSize);
                AddPending(u.slots[i]);
            }
            spare_.push_back(std::move(u));
            undo_.pop_back();
            --saves_;
        }
        return true;
    }

    // Second half of a load: also restore these pages (changed since the newest save).
    void AddDirty(const std::vector<uintptr_t>& dirty) {
        for (uintptr_t a : dirty)
            if (uint32_t s = SlotOf(a); s != kNone) AddPending(s);
    }
    // Leaves these whole pages alone in the coming Apply: their contents mean nothing in the
    // save we go back to. Live memory then differs from the mirror there, so before they mean
    // something again, they must be passed to Save as dirty.
    void Skip(uintptr_t begin, uintptr_t end) {
        for (uintptr_t a = begin; a < end; a += kPageSize)
            if (uint32_t s = SlotOf(a); s != kNone && pages_[s].stamp == stamp_) pages_[s].stamp = stamp_ - 1;
    }
    // Whether Apply is going to write to the page that holds `a`.
    bool Pending(uintptr_t a) const {
        uint32_t s = SlotOf(a);
        return s != kNone && pages_[s].stamp == stamp_;
    }
    // Copies the pending pages to live memory, never writing to the holes (NormalizeRanges).
    size_t Apply(const std::vector<Range>& holes) {
        size_t written = 0;
        for (uint32_t s : pending_) {
            if (pages_[s].stamp != stamp_) continue;  // skipped
            auto* live = reinterpret_cast<uint8_t*>(pages_[s].addr);
            uint64_t changed = ChangedChunks(live, Mirror(s));
            pages_[s].changed = changed;
            if (!changed) continue;
            if (fine_.size() < pages_.size()) fine_.resize(pages_.size());
            for (uint32_t i = 0; i < 64; ++i)
                if (changed >> i & 1) fine_[s][i] = ChangedWords(live + i * kChunk, Mirror(s) + i * kChunk);
            CopyAround(pages_[s].addr, Mirror(s), kPageSize, holes);
            ++written;
        }
        pending_.clear();
        return written;
    }

    // Whether the last Apply found different bytes in [a, a + n), to within 8 bytes.
    bool Changed(uintptr_t a, uint32_t n) const {
        for (uintptr_t end = a + n; a < end;) {
            uint32_t in = uint32_t(a % kPageSize), k = uint32_t(std::min<uintptr_t>(end - a, kPageSize - in));
            if (uint32_t s = SlotOf(a); s != kNone && pages_[s].stamp == stamp_) {
                uint32_t first = in / kChunk, last = (in + k - 1) / kChunk;
                uint64_t mask = (~uint64_t(0) >> (63 - last)) & (~uint64_t(0) << first);
                for (uint64_t hit = pages_[s].changed & mask; hit; hit &= hit - 1) {
                    uint32_t i = uint32_t(std::countr_zero(hit));
                    uint32_t from = i == first ? in % kChunk / 8 : 0, to = i == last ? (in + k - 1) % kChunk / 8 : 7;
                    if (fine_[s][i] & (0xFF >> (7 - to)) & (0xFF << from)) return true;
                }
            }
            a += k;
        }
        return false;
    }

    // The mirror's bytes. False if any of them isn't tracked.
    bool Read(uintptr_t addr, void* out, uint32_t n) const {
        auto* o = static_cast<uint8_t*>(out);
        while (n) {
            uint32_t s = SlotOf(addr), in = uint32_t(addr % kPageSize), k = std::min(n, kPageSize - in);
            if (s == kNone) return false;
            std::memcpy(o, Mirror(s) + in, k);
            addr += k; o += k; n -= k;
        }
        return true;
    }
    bool Contains(uintptr_t addr) const { return SlotOf(addr) != kNone; }

    // f(live address, mirror bytes) for every tracked page.
    template <typename F>
    void ForEachPage(F f) const {
        for (uint32_t s = 0; s < pages_.size(); ++s) f(pages_[s].addr, Mirror(s));
    }
    size_t PageCount() const { return pages_.size(); }
    size_t UndoPages() const {
        size_t n = 0;
        for (auto& u : undo_) n += u.slots.size();
        return n;
    }

private:
    static constexpr uint32_t kNone = 0xFFFFFFFF, kChunkPages = 256;
    static constexpr uint32_t kChunk = kPageSize / 64;
    // One bit per 8 bytes of a chunk.
    static uint8_t ChangedWords(const uint8_t* x, const uint8_t* y) {
        uint8_t mask = 0;
        for (uint32_t i = 0; i < 8; ++i)
            if (std::memcmp(x + i * 8, y + i * 8, 8) != 0) mask |= uint8_t(1 << i);
        return mask;
    }
    static uint64_t ChangedChunks(const uint8_t* x, const uint8_t* y) {
        if (std::memcmp(x, y, kPageSize) == 0) return 0;
        uint64_t mask = 0;
        for (uint32_t i = 0; i < 64; ++i)
            if (std::memcmp(x + i * kChunk, y + i * kChunk, kChunk) != 0) mask |= uint64_t(1) << i;
        return mask;
    }
    struct Region {
        uintptr_t base;
        uint32_t pages;
        std::vector<uint32_t> slot;
    };
    struct Page {
        uintptr_t addr;
        uint32_t stamp;
        uint64_t changed;  // one bit per 64 bytes, valid if stamp is current
    };
    struct Undo {
        std::vector<uint32_t> slots;
        std::vector<uint8_t> old;
    };

    uint8_t* Mirror(uint32_t s) const { return chunks_[s / kChunkPages].get() + size_t(s % kChunkPages) * kPageSize; }
    uint32_t SlotOf(uintptr_t a) const {
        for (auto& r : regions_)
            if (a >= r.base && a - r.base < uintptr_t(r.pages) * kPageSize) return r.slot[(a - r.base) / kPageSize];
        return kNone;
    }
    void AddPending(uint32_t s) {
        if (pages_[s].stamp == stamp_) return;
        pages_[s].stamp = stamp_;
        pages_[s].changed = 0;
        pending_.push_back(s);
    }
    Undo TakeSpare() {
        if (spare_.empty()) return {};
        Undo u = std::move(spare_.back());
        spare_.pop_back();
        u.slots.clear();
        u.old.clear();
        return u;
    }

    std::vector<Region> regions_;
    std::vector<Page> pages_;
    std::vector<std::array<uint8_t, 64>> fine_;  // per page and chunk: which 8 bytes, if the chunk changed
    std::vector<std::unique_ptr<uint8_t[]>> chunks_;
    std::deque<Undo> undo_;     // undo_[i] turns save i+1 into save i
    std::vector<Undo> spare_;   // reused buffers
    std::vector<uint32_t> pending_;
    size_t saves_ = 0;
    uint32_t stamp_ = 0;
};

}  // namespace bsr

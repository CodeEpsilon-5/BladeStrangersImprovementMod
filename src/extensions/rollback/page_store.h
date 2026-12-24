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
#include "pointer.h"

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
        fresh.fine_ = std::move(fine_);
        for (Undo& undo : undo_) { fresh.spare_.push_back(std::move(undo)); }
        // Extensions can have far more saves than an online round, which would never need all that memory.
        if (fresh.spare_.size() > kMostSpare) { fresh.spare_.resize(kMostSpare); }
        *this = std::move(fresh);
    }

    // Regions are page aligned and don't overlap. Returns the region's index.
    auto AddRegion(uintptr_t base, uint32_t pages) -> size_t {
        regions_.push_back({base, pages, std::vector<uint32_t>(pages, kNone)});
        return regions_.size() - 1;
    }

    // Starts tracking a page, taking its current contents as what every save holds for it.
    // For pages that meant nothing to the game before now.
    void Track(size_t region, uint32_t page) {
        Region& tracked_region = regions_[region];
        if (page >= tracked_region.pages || tracked_region.slot[page] != kNone) { return; }
        auto slot = uint32_t(pages_.size());
        if (slot / kChunkPages == chunks_.size()) { chunks_.push_back(std::make_unique_for_overwrite<PageChunk>()); }
        tracked_region.slot[page] = slot;
        pages_.push_back({tracked_region.base + (uintptr_t(page) * kPageSize), 0, 0});
        std::memcpy(Mirror(slot), AsPointer<void*>(pages_[slot].addr), kPageSize);
    }
    [[nodiscard]] auto Tracked(size_t region, uint32_t page) const -> bool {
        return page < regions_[region].pages && regions_[region].slot[page] != kNone;
    }

    // `dirty`: addresses of all pages that may have changed since the last Save or Load.
    // Pages that aren't tracked are ignored. Returns how many really changed.
    auto Save(const std::vector<uintptr_t>& dirty) -> size_t {
        if (saves_++ == 0) {  // the first save has no older one to go back to
            // Now, because the first load has less time. With room for memory that comes into use later.
            if (fine_.size() < pages_.size()) { fine_.resize(pages_.size() + (pages_.size() / 4)); }
            for (uintptr_t page_address : dirty) {
                if (uint32_t slot = SlotOf(page_address); slot != kNone) {
                    std::memcpy(Mirror(slot), AsPointer<void*>(page_address), kPageSize);
                }
            }
            return dirty.size();
        }
        Undo undo = TakeSpare();
        for (uintptr_t page_address : dirty) {
            uint32_t slot = SlotOf(page_address);
            if (slot == kNone) { continue; }
            const auto* live = AsPointer<const uint8_t*>(page_address);
            uint8_t* mirror = Mirror(slot);
            if (std::memcmp(mirror, live, kPageSize) == 0) { continue; }
            undo.slots.push_back(slot);
            undo.old.insert(undo.old.end(), mirror, mirror + kPageSize);
            std::memcpy(mirror, live, kPageSize);
        }
        size_t changed = undo.slots.size();
        undo_.push_back(std::move(undo));
        return changed;
    }

    [[nodiscard]] auto Saves() const -> size_t { return saves_; }

    // Drops the oldest saves until at most `keep` are left.
    void Trim(size_t keep) {
        while (saves_ > keep && saves_ > 1) {
            spare_.push_back(std::move(undo_.front()));
            undo_.pop_front();
            --saves_;
        }
    }

    // Drops one save between others: 0 is the oldest, which Trim drops, and the newest one can't go.
    void Drop(size_t index) {
        if (index == 0 || index >= undo_.size()) { return; }
        // Going back over the gap: what changed after the older save, and what else changed after this one.
        Undo& older = undo_[index - 1];
        const Undo& dropped = undo_[index];
        std::vector<bool> there(pages_.size());
        for (const uint32_t slot : older.slots) { there[slot] = true; }
        const auto missing =
            static_cast<size_t>(std::ranges::count_if(dropped.slots, [&](uint32_t slot) -> bool { return !there[slot]; }));
        older.slots.reserve(older.slots.size() + missing);
        older.old.reserve(older.old.size() + (missing * kPageSize));
        for (size_t i = 0; i < dropped.slots.size(); ++i) {
            if (there[dropped.slots[i]]) { continue; }
            const uint8_t* old = &dropped.old[i * kPageSize];
            older.slots.push_back(dropped.slots[i]);
            older.old.insert(older.old.end(), old, old + kPageSize);
        }
        undo_.erase(undo_.begin() + static_cast<ptrdiff_t>(index));
        --saves_;
    }

    // Makes the mirror equal the save `back` saves ago (0 = newest) and forgets newer ones.
    // Live memory is untouched until Apply.
    auto Rewind(size_t back) -> bool {
        if (back >= saves_) { return false; }
        ++stamp_;
        pending_.clear();
        for (; back != 0; --back) {
            Undo& undo = undo_.back();
            for (size_t i = 0; i < undo.slots.size(); ++i) {
                std::memcpy(Mirror(undo.slots[i]), &undo.old[i * kPageSize], kPageSize);
                AddPending(undo.slots[i]);
            }
            spare_.push_back(std::move(undo));
            undo_.pop_back();
            --saves_;
        }
        return true;
    }

    // Second half of a load: also restore these pages (changed since the newest save).
    void AddDirty(const std::vector<uintptr_t>& dirty) {
        for (uintptr_t page_address : dirty) {
            if (uint32_t slot = SlotOf(page_address); slot != kNone) { AddPending(slot); }
        }
    }
    // Leaves these whole pages alone in the coming Apply: their contents mean nothing in the
    // save we go back to. Live memory then differs from the mirror there, so before they mean
    // something again, they must be passed to Save as dirty.
    void Skip(uintptr_t begin, uintptr_t end) {
        for (uintptr_t page_address = begin; page_address < end; page_address += kPageSize) {
            if (uint32_t slot = SlotOf(page_address); slot != kNone && pages_[slot].stamp == stamp_) {
                pages_[slot].stamp = stamp_ - 1;
            }
        }
    }
    // Whether Apply is going to write to the page that holds `address`.
    [[nodiscard]] auto Pending(uintptr_t address) const -> bool {
        uint32_t slot = SlotOf(address);
        return slot != kNone && pages_[slot].stamp == stamp_;
    }
    // Copies the pending pages to live memory, never writing to the holes (NormalizeRanges).
    auto Apply(const std::vector<Range>& holes) -> size_t {
        size_t written = 0;
        for (uint32_t slot : pending_) {
            if (pages_[slot].stamp != stamp_) {
                continue;  // skipped
            }
            auto* live = AsPointer<uint8_t*>(pages_[slot].addr);
            uint64_t changed = ChangedChunks(live, Mirror(slot));
            pages_[slot].changed = changed;
            if (changed == 0) { continue; }
            if (fine_.size() < pages_.size()) { fine_.resize(pages_.size()); }
            for (uint32_t i = 0; i < kChunks; ++i) {
                if ((changed >> i & 1) != 0) {
                    fine_[slot][i] = ChangedWords(live + (i * kChunk), Mirror(slot) + (i * kChunk));
                }
            }
            CopyAround(pages_[slot].addr, Mirror(slot), kPageSize, holes);
            ++written;
        }
        pending_.clear();
        return written;
    }

    // Whether the last Apply found different bytes in [address, address + n), to within 8 bytes.
    [[nodiscard]] auto Changed(uintptr_t address, uint32_t n) const -> bool {
        for (uintptr_t end = address + n; address < end;) {
            auto offset = uint32_t(address % kPageSize);
            uint32_t length = uint32_t(std::min<uintptr_t>(end - address, kPageSize - offset));
            if (uint32_t slot = SlotOf(address); slot != kNone && pages_[slot].stamp == stamp_) {
                uint32_t first = offset / kChunk;
                uint32_t last = (offset + length - 1) / kChunk;
                uint64_t mask = (~uint64_t(0) >> (kChunks - 1 - last)) & (~uint64_t(0) << first);
                for (uint64_t hit = pages_[slot].changed & mask; hit != 0; hit &= hit - 1) {
                    auto chunk = uint32_t(std::countr_zero(hit));
                    uint32_t from = chunk == first ? offset % kChunk / kWord : 0;
                    uint32_t last_word = chunk == last ? (offset + length - 1) % kChunk / kWord : kWords - 1;
                    if ((fine_[slot][chunk] & (kAllWords >> (kWords - 1 - last_word)) & (kAllWords << from)) != 0) {
                        return true;
                    }
                }
            }
            address += length;
        }
        return false;
    }

    // The mirror's bytes. False if any of them isn't tracked.
    auto Read(uintptr_t addr, void* out, uint32_t n) const -> bool {
        auto* output = static_cast<uint8_t*>(out);
        while (n != 0) {
            uint32_t slot = SlotOf(addr);
            auto offset = uint32_t(addr % kPageSize);
            uint32_t length = std::min(n, kPageSize - offset);
            if (slot == kNone) { return false; }
            std::memcpy(output, Mirror(slot) + offset, length);
            addr += length; output += length; n -= length;
        }
        return true;
    }
    [[nodiscard]] auto Contains(uintptr_t addr) const -> bool { return SlotOf(addr) != kNone; }

    // f(live address, mirror bytes) for every tracked page.
    template <typename F>
    void ForEachPage(F visit) const {
        for (uint32_t slot = 0; slot < pages_.size(); ++slot) { visit(pages_[slot].addr, Mirror(slot)); }
    }
    [[nodiscard]] auto PageCount() const -> size_t { return pages_.size(); }
    [[nodiscard]] auto UndoPages() const -> size_t {
        size_t count = 0;
        for (const auto& undo : undo_) { count += undo.slots.size(); }
        return count;
    }

private:
    static constexpr uint32_t kNone = 0xFFFFFFFF, kChunkPages = 256;
    static constexpr size_t kMostSpare = 16;
    using PageChunk = std::array<uint8_t, size_t(kChunkPages) * kPageSize>;
    static constexpr uint32_t kChunks = 64, kChunk = kPageSize / kChunks;  // per page, and the bytes of one
    static constexpr uint32_t kWord = 8, kWords = kChunk / kWord;          // bytes, and per chunk
    static constexpr uint32_t kAllWords = 0xFF;
    // One bit per word of a chunk.
    static auto ChangedWords(const uint8_t* left, const uint8_t* right) -> uint8_t {
        uint8_t mask = 0;
        for (uint32_t i = 0; i < kWords; ++i) {
            if (std::memcmp(left + (i * kWord), right + (i * kWord), kWord) != 0) { mask |= uint8_t(1 << i); }
        }
        return mask;
    }
    static auto ChangedChunks(const uint8_t* left, const uint8_t* right) -> uint64_t {
        if (std::memcmp(left, right, kPageSize) == 0) { return 0; }
        uint64_t mask = 0;
        for (uint32_t i = 0; i < kChunks; ++i) {
            if (std::memcmp(left + (i * kChunk), right + (i * kChunk), kChunk) != 0) { mask |= uint64_t(1) << i; }
        }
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

    [[nodiscard]] auto Mirror(uint32_t slot) const -> uint8_t* {
        return chunks_[slot / kChunkPages]->data() + (size_t(slot % kChunkPages) * kPageSize);
    }
    [[nodiscard]] auto SlotOf(uintptr_t address) const -> uint32_t {
        for (const auto& region : regions_) {
            if (address >= region.base && address - region.base < uintptr_t(region.pages) * kPageSize) {
                return region.slot[(address - region.base) / kPageSize];
            }
        }
        return kNone;
    }
    void AddPending(uint32_t slot) {
        if (pages_[slot].stamp == stamp_) { return; }
        pages_[slot].stamp = stamp_;
        pages_[slot].changed = 0;
        pending_.push_back(slot);
    }
    auto TakeSpare() -> Undo {
        if (spare_.empty()) { return {}; }
        Undo undo = std::move(spare_.back());
        spare_.pop_back();
        undo.slots.clear();
        undo.old.clear();
        return undo;
    }

    std::vector<Region> regions_;
    std::vector<Page> pages_;
    std::vector<std::array<uint8_t, kChunks>> fine_;  // per page and chunk: which 8 bytes, if the chunk changed
    std::vector<std::unique_ptr<PageChunk>> chunks_;
    std::deque<Undo> undo_;     // undo_[i] turns save i+1 into save i
    std::vector<Undo> spare_;   // reused buffers
    std::vector<uint32_t> pending_;
    size_t saves_ = 0;
    uint32_t stamp_ = 0;
};

}  // namespace bsr

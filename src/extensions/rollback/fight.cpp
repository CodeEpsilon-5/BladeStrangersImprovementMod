#include "fight.h"

#include <algorithm>
#include <cstring>

#include "addresses.h"
#include "log.h"
#include "pointer.h"
#include "rtti.h"
#include "state.h"

namespace bsr {

auto FightSampler::Find() -> bool {
    constexpr uint32_t kFighterMax = 0x3000;
    fighters_.clear();
    ForEachSavedObject([&](uintptr_t object, const char* cls) {
        if (std::strncmp(cls, ".?AVLCharacter_", 15) == 0) fighters_.push_back({object, kFighterMax, cls + 4, 0});
    });
    std::sort(fighters_.begin(), fighters_.end(), [](auto& left, auto& right) { return left.addr < right.addr; });
    for (size_t i = 0; i + 1 < fighters_.size(); ++i)
        fighters_[i].size = std::min<uint32_t>(kFighterMax, uint32_t(fighters_[i + 1].addr - fighters_[i].addr) & ~3u);
    size_ = kRngBytes;
    for (auto& fighter : fighters_) {
        fighter.sample_offset = size_;
        size_ += fighter.size;
    }
    round_ = size_;
    objects_ = round_ + kRoundWords * 4;
    size_ = objects_ + addr::kObjectSlots * kObjectWords * 4;
    if (fighters_.empty() || fighters_.size() > 4) {
        Log("found %zu fighters, not starting (use it during a match or training)", fighters_.size());
        return false;
    }
    vtables_.clear();
    for (auto& fighter : fighters_) vtables_.push_back(*AsPointer<uint32_t*>(fighter.addr));
    return true;
}

auto FightSampler::RoundIndex() const -> uint32_t {
    uint32_t mode = *AsPointer<uint32_t*>(Rva(addr::kBattleModePtr));
    return mode ? *AsPointer<uint32_t*>(uintptr_t(mode) + addr::kBattleRound) : 0;
}

auto FightSampler::Alive() const -> bool {
    for (size_t i = 0; i < fighters_.size(); ++i)
        if (*AsPointer<uint32_t*>(fighters_[i].addr) != vtables_[i]) return false;
    return !fighters_.empty();
}

auto FightSampler::NameOf(size_t off) const -> std::string {
    char text[80];
    if (off >= objects_) {
        static const char* const kWhat[kObjectWords] = {"class", "handle", "x", "y", "z"};
        uint32_t slot = uint32_t(off - objects_) / 4 / kObjectWords;
        uintptr_t now = AsPointer<uint32_t*>(Rva(addr::kObjectTable))[slot];
        const char* cls = now ? ClassNameOf(now) : nullptr;
        snprintf(text, sizeof(text), "object %u (now %.40s) %s", slot, cls ? cls : "none", kWhat[(off - objects_) / 4 % kObjectWords]);
        return text;
    }
    std::string name = "battle RNG";
    if (off >= round_) {
        snprintf(text, sizeof(text), "battle mode+%#zx", off - round_ + addr::kBattleRound);
        return text;
    }
    for (auto& fighter : fighters_)
        if (off >= fighter.sample_offset && off < fighter.sample_offset + fighter.size) {
            name = fighter.name;
            off -= fighter.sample_offset;
            break;
        }
    snprintf(text, sizeof(text), "+%#zx", off);
    return name + text;
}

void FightSampler::Take(uint8_t* out) const {
    std::memcpy(out, AsPointer<void*>(Rva(addr::kRngB)), kRngBytes);
    for (auto& fighter : fighters_)
        std::memcpy(out + fighter.sample_offset, AsPointer<void*>(fighter.addr), fighter.size);
    std::memset(out + round_, 0, size_ - round_);
    if (uint32_t mode = *AsPointer<uint32_t*>(Rva(addr::kBattleModePtr)))
        std::memcpy(out + round_, AsPointer<void*>(mode + addr::kBattleRound), kRoundWords * 4);
    auto* table = AsPointer<const uint32_t*>(Rva(addr::kObjectTable));
    for (uint32_t i = 0; i < addr::kObjectSlots; ++i) {
        if (!table[i]) continue;
        uint8_t* destination = out + objects_ + i * kObjectWords * 4;
        std::memcpy(destination, AsPointer<void*>(uintptr_t(table[i])), 8);  // vtable, handle
        std::memcpy(destination + 8, AsPointer<void*>(uintptr_t(table[i]) + addr::kObjectPosition), 12);
    }
}

auto KnownDrawingField(uint32_t off) -> bool {
    // Two short histories that the tick shifts along and drawing fills, two afterimage trackers
    // (0x24C bytes each), and five fields that F4 saw change between ticks.
    return off == 0x900 || (off >= 0x9C0 && off <= 0x9C8) || off == 0xA94 || (off >= 0x90C && off < 0x91C) || (off >= 0x960 && off < 0x980) || (off >= 0xA9C && off < 0xF34);
}

}  // namespace bsr

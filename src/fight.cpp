#include "fight.h"

#include <algorithm>
#include <cstring>

#include "addresses.h"
#include "log.h"
#include "rtti.h"
#include "state.h"

namespace bsr {

bool FightSampler::Find() {
    constexpr uint32_t kFighterMax = 0x3000;
    fighters_.clear();
    ForEachSavedObject([&](uintptr_t p, const char* cls) {
        if (std::strncmp(cls, ".?AVLCharacter_", 15) == 0) fighters_.push_back({p, kFighterMax, cls + 4, 0});
    });
    std::sort(fighters_.begin(), fighters_.end(), [](auto& x, auto& y) { return x.addr < y.addr; });
    for (size_t i = 0; i + 1 < fighters_.size(); ++i)
        fighters_[i].size = std::min<uint32_t>(kFighterMax, uint32_t(fighters_[i + 1].addr - fighters_[i].addr) & ~3u);
    size_ = kRngBytes;
    for (auto& f : fighters_) {
        f.sample_offset = size_;
        size_ += f.size;
    }
    round_ = size_;
    objects_ = round_ + kRoundWords * 4;
    size_ = objects_ + addr::kObjectSlots * kObjectWords * 4;
    if (fighters_.empty() || fighters_.size() > 4) {
        Log("found %zu fighters, not starting (use it during a match or training)", fighters_.size());
        return false;
    }
    vtables_.clear();
    for (auto& f : fighters_) vtables_.push_back(*reinterpret_cast<uint32_t*>(f.addr));
    return true;
}

uint32_t FightSampler::RoundIndex() const {
    uint32_t mode = *reinterpret_cast<uint32_t*>(Rva(addr::kBattleModePtr));
    return mode ? *reinterpret_cast<uint32_t*>(uintptr_t(mode) + addr::kBattleRound) : 0;
}

bool FightSampler::Alive() const {
    for (size_t i = 0; i < fighters_.size(); ++i)
        if (*reinterpret_cast<uint32_t*>(fighters_[i].addr) != vtables_[i]) return false;
    return !fighters_.empty();
}

std::string FightSampler::NameOf(size_t off) const {
    char text[80];
    if (off >= objects_) {
        static const char* const kWhat[kObjectWords] = {"class", "handle", "x", "y", "z"};
        uint32_t slot = uint32_t(off - objects_) / 4 / kObjectWords;
        uintptr_t now = reinterpret_cast<uint32_t*>(Rva(addr::kObjectTable))[slot];
        const char* cls = now ? ClassNameOf(now) : nullptr;
        snprintf(text, sizeof(text), "object %u (now %.40s) %s", slot, cls ? cls : "none", kWhat[(off - objects_) / 4 % kObjectWords]);
        return text;
    }
    std::string name = "battle RNG";
    if (off >= round_) {
        snprintf(text, sizeof(text), "battle mode+%#zx", off - round_ + addr::kBattleRound);
        return text;
    }
    for (auto& f : fighters_)
        if (off >= f.sample_offset && off < f.sample_offset + f.size) {
            name = f.name;
            off -= f.sample_offset;
            break;
        }
    snprintf(text, sizeof(text), "+%#zx", off);
    return name + text;
}

void FightSampler::Take(uint8_t* out) const {
    std::memcpy(out, reinterpret_cast<void*>(Rva(addr::kRngB)), kRngBytes);
    for (auto& f : fighters_) std::memcpy(out + f.sample_offset, reinterpret_cast<void*>(f.addr), f.size);
    std::memset(out + round_, 0, size_ - round_);
    if (uint32_t mode = *reinterpret_cast<uint32_t*>(Rva(addr::kBattleModePtr)))
        std::memcpy(out + round_, reinterpret_cast<void*>(mode + addr::kBattleRound), kRoundWords * 4);
    auto* table = reinterpret_cast<const uint32_t*>(Rva(addr::kObjectTable));
    for (uint32_t i = 0; i < addr::kObjectSlots; ++i) {
        if (!table[i]) continue;
        uint8_t* to = out + objects_ + i * kObjectWords * 4;
        std::memcpy(to, reinterpret_cast<void*>(uintptr_t(table[i])), 8);  // vtable, handle
        std::memcpy(to + 8, reinterpret_cast<void*>(uintptr_t(table[i]) + addr::kObjectPosition), 12);
    }
}

bool KnownDrawingField(uint32_t off) {
    // Two short histories that the tick shifts along and drawing fills, two afterimage trackers
    // (0x24C bytes each), and five fields that F4 saw change between ticks.
    return off == 0x900 || (off >= 0x9C0 && off <= 0x9C8) || off == 0xA94 || (off >= 0x90C && off < 0x91C) || (off >= 0x960 && off < 0x980) || (off >= 0xA9C && off < 0xF34);
}

}  // namespace bsr

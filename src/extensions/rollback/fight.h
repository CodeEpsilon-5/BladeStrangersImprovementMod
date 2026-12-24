#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace bsr {

// The parts of the fight we compare between runs: the battle RNG, both fighters, the round
// (timer, result), and the class, handle and position of every object (projectiles, effects).
struct Fighter {
    uintptr_t addr;
    uint32_t size;
    std::string name;
    size_t sample_offset;
};

class FightSampler {
public:
    // Finds the fighters in the newest save. False if there are none (not in a match).
    auto Find() -> bool;
    [[nodiscard]] auto Fighters() const -> const std::vector<Fighter>& { return fighters_; }

    static constexpr size_t kRngBytes = 20;
    // Bytes per sample: battle RNG, each fighter, round, objects.
    [[nodiscard]] auto Size() const -> size_t { return size_; }
    void Take(uint8_t* out) const;
    // "LCharacter_xyz+0x123" for an offset in a sample.
    [[nodiscard]] auto NameOf(size_t offset) const -> std::string;
    [[nodiscard]] static auto RoundIndex() -> uint32_t;  // 0 in the first round and outside a match
    // Whether the same fighters are still there.
    [[nodiscard]] auto Alive() const -> bool;

private:
    std::vector<Fighter> fighters_;
    std::vector<uint32_t> vtables_;
    static constexpr uint32_t kRoundWords = 10, kObjectWords = 5;
    size_t round_ = 0, objects_ = 0, size_ = 0;  // offsets in a sample
};

// Fighter fields that only drawing uses. They depend on how often frames are drawn, so
// they may differ between two runs of the same fight.
auto KnownDrawingField(uint32_t offset) -> bool;

}  // namespace bsr

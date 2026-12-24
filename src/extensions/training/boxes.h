#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace bsr {

enum class BoxKind : uint8_t { kPush, kThrowable, kGuard, kHurt, kAttack, kThrow };

struct Box {
    uint32_t object = 0;  // handle of the fighter or projectile
    BoxKind kind = BoxKind::kPush;
    bool frozen = false;  // the object stood still when the tick began
    std::array<float, 3> center = {}, half_size = {};
};

struct BoxList {
    static constexpr size_t kMostBoxes = 128;
    std::array<Box, kMostBoxes> boxes;
    size_t count = 0;
};

// The boxes that the game compared in the last tick. They are what decides whether something hits.
extern BoxList g_boxes;

// Place in front of each tick.
void BoxesBeforeTick();
// Call when the game is about to compare its boxes: it empties its own lists right after that.
void CollectBoxes();

}  // namespace bsr

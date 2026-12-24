#pragma once
#include <array>
#include <cstddef>
#include <cstdint>

namespace bsr {

constexpr size_t kFighterCount = 2;

// The object that belongs to a handle, or 0 if it is gone.
auto ObjectFromHandle(uint32_t handle) -> uintptr_t;
auto HandleOf(uintptr_t object) -> uint32_t;
auto OwnerOf(uintptr_t object) -> uint32_t;  // handle of the fighter that a projectile belongs to
// While the game stands still for a super move.
auto InSceneFreeze(uintptr_t object) -> bool;
// In hitstop, or while the game stands still for a super move. The game doesn't
// update the object then.
auto IsFrozen(uintptr_t object) -> bool;

// Both fighters, or zeros while there is no fight on the screen.
auto CurrentFighters() -> std::array<uintptr_t, kFighterCount>;
auto InTrainingMode() -> bool;
// While the game plays a recorded match back.
auto InReplay() -> bool;
// Goes up by 1 in every tick of a round.
auto ClockOf(uintptr_t fighter) -> uint16_t;

}  // namespace bsr

#pragma once
#include <cstdint>

namespace bsr {

// The parts of a match that must be equal on every PC, as hashes that the players compare.
// Never hash an address: the game is loaded somewhere else on every PC, and so are its heaps. That
// includes the first 4 bytes of every C++ object. tests/shared_state_test.cpp checks this.
struct SharedState {
    uint32_t rng, round, objects;
};
auto ReadSharedState() -> SharedState;
auto RoundId(const SharedState& state, uint32_t tick) -> uint32_t;  // both players get the same for a round
auto FightChecksum() -> uint32_t;  // for GekkoNet, on every tick

}  // namespace bsr

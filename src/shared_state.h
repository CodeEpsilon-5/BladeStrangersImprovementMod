#pragma once
#include <cstdint>

namespace bsr {

// The parts of a match that must be equal on every PC, as hashes that the players compare.
// Never hash an address: the game is loaded somewhere else on every PC, and so are its heaps. That
// includes the first 4 bytes of every C++ object. tests/shared_state_test.cpp checks this.
struct SharedState {
    uint32_t rng, round, objects;
};
SharedState ReadSharedState();
uint32_t RoundId(const SharedState& state, uint32_t tick);  // both players get the same for a round
uint32_t FightChecksum();  // for GekkoNet, on every tick

}  // namespace bsr

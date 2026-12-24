#pragma once
#include <array>
#include <cstdint>

namespace bsr {

// People who watch an online match get the inputs of both fighters from the game, a second or more
// late, and play them back like a replay. The game sends them from its own netcode, which stands
// still during a round with rollback. So here the mod lets the game send, but only what can't
// change any more: a spectator can't go back. Spectators don't need the mod for this.

// How many inputs of each player the game has recorded in this round so far.
struct RecordedInputs {
    std::array<uint32_t, 2> count = {};
};
auto RecordedSoFar() -> RecordedInputs;

void SpectatorsRoundStart();  // before the first save of the round
// After each tick, never while replaying: lets the game send the inputs up to these counts.
void SpectatorsSend(const RecordedInputs& final);
// Before the game's own netcode takes over again. It sends the rest by itself.
void SpectatorsRoundEnd();

// On the PC of a spectator, on every tick: keeps track of how far behind the match it is.
void SpectatorsWatch();

}  // namespace bsr

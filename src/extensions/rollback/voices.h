#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

namespace bsr {

// Every RSoundData counts how many voices are playing it. The counts are in memory a load
// restores, the voices are not. A line that ended after the save would count as playing
// forever, and the game never frees its slot in the table of 32 character voice lines. Once
// the table is full, no character speaks again until the game is restarted.

// The sound data that is playing now. Call with the sound lock held.
auto PlayingSounds() -> std::vector<uintptr_t>;

// Right after a load wrote memory: makes the counts match the voices that really play.
// `at_save` is PlayingSounds() from the save. Returns the objects it changed. Call with the
// sound lock and the sound data lock held.
auto FixPlayCounts(const std::vector<uintptr_t>& at_save, bool (*restored)(uintptr_t)) -> std::vector<uintptr_t>;

// Logs how full the table of voice lines is.
void LogVoiceSlots();

// The end of a round waits until the winner's line is over. That depends on real time and on
// each player's sound settings, so with rollback the next round could start on a different tick
// for each player, or for a replay. While `enabled`, it waits a fixed number of ticks instead.
struct LineWait {
    uint32_t start = 0, last = 0;  // ticks: the first and the latest question of this wait
};
auto LineWaitInit(uint32_t& (*tick_counter)()) -> bool;
void FixedLineWait(bool enabled);
auto CurrentLineWait() -> LineWait&;  // belongs in every save

}  // namespace bsr

#pragma once
#include <cstdint>

namespace bsr {

// Keeps sounds going through a rollback. A load can't take back a sound the player already
// hears. So the sounds that started after the save are set aside, still playing, and their
// channels become free, as they were at the save. When the replay plays the same sound again
// it gets the running one back. What the replay never asks for is ended.
auto SoundsInit(uint32_t& (*tick_counter)()) -> bool;

// Both with the sound lock held.
void SoundsAfterSave(uint32_t number);
// Before memory goes back to save `target`. `was_saved(data)`: whether that sound data also
// exists in that save.
void SoundsBeforeLoad(uint32_t target, bool (*was_saved)(uintptr_t));

// After a tick of the game's own loop, with all its replays done.
void SoundsAfterRealTick();

void LogSounds();  // counts since the last call

}  // namespace bsr

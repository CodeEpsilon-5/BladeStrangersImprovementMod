#pragma once
#include <cstdint>

namespace bsr {

// F7: is the game deterministic? Saves, records the inputs of the next kSyncTicks ticks
// while you play, loads, replays the same inputs, and compares both runs tick by tick.
// A rollback netcode needs both runs to be identical.
void SyncTestStart();
auto SyncTestRunning() -> bool;

// Called around every game tick.
void SyncTestBeforeTick();
void SyncTestAfterTick();

}  // namespace bsr

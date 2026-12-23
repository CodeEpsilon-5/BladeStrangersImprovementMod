#pragma once

namespace bsr {

// The game's network code lives in the same heap as the fight, and its threads keep running
// during a rollback. A load must not turn its memory back, or packets and connections break.
//
// Protect() finds the network objects by class name, and the plain memory they point to, and
// tells the save states to leave them alone. From then on, threads other than the game's also
// get their new memory from a separate heap that isn't saved.
void NetworkMemoryProtect();
void NetworkMemoryRelease();
void NetworkMemoryLog();

}  // namespace bsr

#pragma once
#include <functional>

namespace bsr {

// F4: the real thing, offline. First saves on every tick; then, on every tick, also goes
// back 7 ticks and plays them again with the same inputs, as rollback netcode would.
// Checks that every replayed tick gives the same fight, and measures the time it takes.
void StressStart();
auto StressRunning() -> bool;
void StressTick(const std::function<void()>& tick);  // instead of the game's own tick

}  // namespace bsr

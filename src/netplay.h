#pragma once
#include <functional>

namespace bsr {

// The game driven by a GekkoNet session. For now only F3: its offline stress session, which
// rolls back on every tick and compares checksums. Unlike F4, the fight gets its inputs the
// way it will online: one small number per player, instead of recorded device state.
void NetplayStressStart();
auto NetplayRunning() -> bool;
void NetplayTick(const std::function<void()>& tick);  // instead of the game's own tick

}  // namespace bsr

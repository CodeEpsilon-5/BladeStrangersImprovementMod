#pragma once

namespace bsr {

// Follows the game's own online play. When both players have the mod, the two copies talk to each
// other over Steam: they measure the ping, compare the state of the match on the same tick, and
// play each round with rollback (online_round.h). Everything ends up in the log.
//
// The game's netcode is delay-based: a tick runs only once every player's input for it is there.
// It starts counting at a "synchronized start", which comes out on the same tick for everyone.
auto OnlineInit() -> bool;

// Whether this copy can play with rollback at all. Set once, when the mod has started.
enum class RollbackStart { kNotYet, kReady, kFailed };
void SetRollbackStart(RollbackStart start);
auto CurrentRollbackStart() -> RollbackStart;
auto OnlineSession() -> bool;  // whether the game has an online session, so tests must not start

}  // namespace bsr

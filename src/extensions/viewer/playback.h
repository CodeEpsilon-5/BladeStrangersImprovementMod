#pragma once
// Plays a replay with the game's own player of recorded rounds, moves through it, and lets the player take over.
#include <cstddef>
#include <cstdint>
#include <string>

#include "bsim_extension.h"

namespace bsr {

enum class Command : uint8_t {
    kStop,
    kTakeFirst,
    kTakeSecond,
    kBackToReplay,
    kAgain,
    kSlower,
    kFaster,
    kBack,
    kForward,
    kPreviousRound,
    kNextRound,
};

enum class Phase : uint8_t {
    kNone,
    kLoading,
    kWatching,
    kCountdown,  // before the player takes over
    kTaken,
    kLeaving,  // for the main menu, or for another round
};

// For what is on the screen.
struct PlaybackStatus {
    Phase phase = Phase::kNone;
    size_t round = 0, rounds = 0;
    uint32_t time = 0, length = 0;  // of the round, in ticks
    const char* speed = "";
    size_t fighter = 0;      // taken over by the player
    int countdown = 0;       // ticks
    bool different = false;  // the fight goes another way than when it was recorded
    std::string message;     // or empty
};

auto PlaybackStart(const BsimCore* core) -> bool;  // puts in the hooks
auto PlaybackStop() -> bool;                       // also ends the replay
// Plays this file, once the game is in a menu where a fight can begin.
void PlayReplay(const std::wstring& path);
void Do(Command command);
void PlaybackTick(void(__cdecl* run_tick)());
auto Status() -> PlaybackStatus;

}  // namespace bsr

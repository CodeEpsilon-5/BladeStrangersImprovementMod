#pragma once
// The game's own recorder and player of matches, which it has for spectators. docs/replays.md says how they work.
// The game's thread only, between two ticks.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>

#include "replay_file.h"

namespace bsr {

enum class ReplayMode : uint8_t { kNone, kRecording, kPlaying };

auto CurrentReplayMode() -> ReplayMode;
// `screen_afterwards`: where the game goes after a playback. addr::kNoScreen: to the results.
void SetReplayMode(ReplayMode mode, uint32_t screen_afterwards);
void ClearReplayRounds();
auto ReplayRoundCount() -> size_t;
auto ReplayRoundAddress(size_t index) -> uintptr_t;
auto RoundBeingRecorded() -> std::optional<size_t>;
auto RoundBeingRead() -> std::optional<size_t>;
// How many inputs a round has, or how many of them have been read, of the fighter with more of them.
auto RecordedInputs(size_t index) -> uint32_t;
auto InputsRead(size_t index) -> uint32_t;
// Its header and inputs. The caller knows the rest.
auto CopyRound(size_t index) -> ReplayRound;
// Adds a round to the game's list. Returns whether it took all of it.
auto GiveRound(const ReplayRound& round) -> bool;

// The object that runs a match, or 0, and what it does right now.
auto CurrentBattleMode() -> uintptr_t;
auto CurrentBattleState() -> uint32_t;
// Both fighters, or zeros if they aren't there.
auto ReplayFighterObjects() -> std::array<uintptr_t, kReplayFighters>;

// What the game leaves unset in its fighters. Only before a round begins, in state addr::kBattleWaiting.
using UnsetMemory = decltype(ReplayRound::unset);
auto ReadUnsetMemory() -> std::optional<UnsetMemory>;
void WriteUnsetMemory(const UnsetMemory& memory);

// Of what decides the fight: the random numbers, the round and its time, where the fighters are, and their gauges.
auto HashFight() -> uint32_t;

}  // namespace bsr

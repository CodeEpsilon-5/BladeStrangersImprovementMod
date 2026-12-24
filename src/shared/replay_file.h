#pragma once
// A recorded match as a file: what the game's own recorder keeps of each round, and what it leaves out. The recorder
// writes these files and the viewer reads them. Nothing here needs the game, so tests/replay_file_test.cpp can check it.
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace bsr {

constexpr size_t kReplayHeaderSize = 0x58;  // the game's own header of a round
constexpr size_t kReplayFighters = 2;
constexpr size_t kUnsetValues = 8;

// The buttons of one fighter in one tick, as the game keeps them.
struct ReplayInput {
    uint32_t held = 0, pressed = 0, released = 0, repeated = 0;
    bool more = false;  // the next one belongs to the same tick
    auto operator==(const ReplayInput&) const -> bool = default;
};

// What the fight looked like after this many inputs, to notice when a replay goes another way.
struct ReplayCheck {
    uint32_t input = 0;
    uint32_t hash = 0;
    auto operator==(const ReplayCheck&) const -> bool = default;
};

struct ReplayRound {
    std::array<uint8_t, kReplayHeaderSize> header = {};
    // Memory of the fighters that the game never sets: docs/replays.md.
    std::array<std::array<uint32_t, kUnsetValues>, kReplayFighters> unset = {};
    std::array<std::vector<ReplayInput>, kReplayFighters> inputs;
    std::vector<ReplayCheck> checks;  // in order

    // In inputs, so in ticks. The computer has none.
    [[nodiscard]] auto Length() const -> uint32_t;
    auto operator==(const ReplayRound&) const -> bool = default;
};

struct Replay {
    std::string version;  // of winmm.dll
    bool online = false;
    std::vector<ReplayRound> rounds;

    [[nodiscard]] auto Length() const -> uint32_t;
    auto operator==(const Replay&) const -> bool = default;
};

auto PackReplay(const Replay& replay) -> std::vector<uint8_t>;
// Nothing if it isn't a replay that we can play. The file may come from somebody else, so nothing in it is trusted.
auto UnpackReplay(std::span<const uint8_t> bytes) -> std::optional<Replay>;

// For comparing what two PCs have recorded of the same round.
auto HashInputs(const ReplayRound& round) -> uint32_t;

// Like "Curly vs Master 1m35s".
auto DescribeReplay(const Replay& replay) -> std::string;

}  // namespace bsr

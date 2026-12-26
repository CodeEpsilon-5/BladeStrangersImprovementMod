// Writes made-up replays and reads them again, whole, cut off and with mistakes.
#include "replay_file.h"

#include <cstdio>
#include <cstdlib>
#include <span>

namespace {

void Check(bool right, const char* what) {
    if (!right) {
        std::printf("WRONG: %s\n", what);
        std::exit(1);
    }
}

// Like in the third round of a real match, but Curly against Master.
constexpr std::array<uint8_t, bsr::kReplayHeaderSize> kHeader = {
    0x05, 0x01, 0x02, 0x02, 0x01, 0x04, 0x00, 0x00, 0x0e, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,  //
    0x1f, 0xc3, 0x1c, 0xa3, 0x70, 0x34, 0x40, 0x69, 0x07, 0x0c, 0x76, 0x5b, 0x3a, 0x85, 0x40, 0x0b,  //
    0x01, 0x09, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xc0, 0xbf, 0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0x00, 0x00, 0x59, 0x02, 0x00, 0x00, 0x02, 0x06, 0x00, 0x01, 0x00, 0x00, 0x00, 0x00,  //
    0x00, 0x00, 0xc0, 0x3f, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0xd0, 0x07, 0x00, 0x00,  //
};

auto MakeReplay() -> bsr::Replay {
    bsr::Replay replay;
    replay.version = "0.6.1";
    for (uint32_t i = 0; i < 3; ++i) {
        bsr::ReplayRound round;
        round.header = kHeader;
        round.header[0x02] = static_cast<uint8_t>(i);
        round.unset[1][3] = 0xC0000000 + i;
        for (uint32_t tick = 0; tick < 2500; ++tick) {
            // Held for a while, and every 100 ticks two inputs in one tick.
            const bsr::ReplayInput input = {.held = tick / 40, .pressed = tick % 40 == 0 ? 1U : 0U};
            round.inputs[0].push_back(input);
            if (tick % 100 == 50) {
                round.inputs[0].back().more = true;
                round.inputs[0].push_back(input);
            }
            if (i != 1) { round.inputs[1].push_back({.held = 0x80000000U >> (tick % 32)}); }  // the computer in round 2
            if (tick % 60 == 0) { round.checks.push_back({.input = tick, .hash = tick * 12345}); }
        }
        replay.rounds.push_back(round);
    }
    return replay;
}

auto MadeOf(size_t empty_rounds) -> bsr::Replay {
    bsr::Replay replay;
    replay.rounds.resize(empty_rounds);
    for (bsr::ReplayRound& round : replay.rounds) { round.header = kHeader; }
    return replay;
}

}  // namespace

auto main() -> int {
    const bsr::Replay replay = MakeReplay();
    const std::vector<uint8_t> bytes = bsr::PackReplay(replay);
    Check(bsr::UnpackReplay(bytes) == replay, "a replay comes back as it was");
    Check(bsr::DescribeReplay(replay) == "Curly vs Master 2m06s", "the description");
    Check(bsr::DescribeReplay({}) == "Empty", "the description of nothing");
    Check(!bsr::UnpackReplay(bsr::PackReplay({})), "a replay without rounds");

    bsr::Replay changed = replay;
    changed.rounds[0].inputs[1][700].held ^= 1U;
    Check(bsr::HashInputs(changed.rounds[0]) != bsr::HashInputs(replay.rounds[0]), "the hash notices one button");
    Check(bsr::HashInputs(changed.rounds[1]) == bsr::HashInputs(replay.rounds[1]), "the hash of the same inputs");

    for (size_t length = 0; length < bytes.size(); length += length < 200 ? 1 : 997) {
        Check(!bsr::UnpackReplay(std::span(bytes).first(length)), "a file that was cut off");
    }
    for (size_t place = 0; place < bytes.size(); place += place < 200 ? 1 : 997) {
        std::vector<uint8_t> damaged = bytes;
        damaged[place] ^= 0x10U;
        Check(!bsr::UnpackReplay(damaged), "a file with a mistake in it");
    }

    // Written wrong on purpose, so its hash is right.
    changed = replay;
    struct Wrong {
        size_t place;
        std::vector<uint8_t> bytes;
        const char* what;
    };
    const std::vector<Wrong> wrong = {
        {0x00, {7}, "a kind of fight that isn't recorded"},
        {0x01, {0}, "no stage"},
        {0x01, {19}, "a stage that doesn't exist"},
        {0x02, {9}, "too high a round"},
        {0x03, {0}, "no rounds to win"},
        {0x03, {6}, "too many rounds to win"},
        {0x04, {4}, "a time setting that doesn't exist"},
        {0x05, {5}, "a damage setting that doesn't exist"},
        {0x06, {3}, "a first player that doesn't exist"},
        {0x07, {2}, "a last round that is neither yes nor no"},
        {0x08, {0, 0, 1, 0}, "an intro that is too long"},
        {0x10, std::vector<uint8_t>(16, 0), "random numbers that stay zero"},
        {0x20, {3}, "somebody who can't play"},
        {0x21, {0}, "no character"},
        {0x39, {18}, "a character that doesn't exist"},
        {0x3A, {8}, "a color that doesn't exist"},
        {0x23, {2}, "somebody who has won already"},
        {0x28, {0, 0, 0xC0, 0x7F}, "a position that isn't a number"},
        {0x44, {0, 0, 0x80, 0x7F}, "a position without end"},
        {0x40, {0, 0, 0x48, 0x43}, "a position far outside"},
        {0x34, {0xB9, 0x0B}, "too much gauge"},
        {0x4E, {0xB9, 0x0B}, "too much of the other gauge"},
    };
    for (const Wrong& each : wrong) {
        changed = replay;
        for (size_t i = 0; i < each.bytes.size(); ++i) { changed.rounds[2].header[each.place + i] = each.bytes[i]; }
        Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), each.what);
    }
    // Whatever is in the header, reading it doesn't crash.
    for (size_t place = 0; place < bsr::kReplayHeaderSize; ++place) {
        for (uint32_t value = 0; value < 256; ++value) {
            changed = MadeOf(1);
            changed.rounds[0].header[place] = static_cast<uint8_t>(value);
            const auto read = bsr::UnpackReplay(bsr::PackReplay(changed));
            Check(!read || *read == changed, "a header with one other byte");
        }
    }

    // A small file that would need a lot of memory.
    constexpr size_t kHour = 60 * 60 * 60;
    changed = MadeOf(2);
    changed.rounds[0].inputs = {std::vector<bsr::ReplayInput>(kHour), std::vector<bsr::ReplayInput>(kHour)};
    Check(bsr::UnpackReplay(bsr::PackReplay(changed)) == changed, "a match of an hour");
    changed.rounds[1].inputs[0].resize(1);
    Check(bsr::PackReplay(changed).size() < 1000, "equal inputs take no room");
    Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), "one input more than an hour, in another round");

    changed = replay;
    changed.rounds[0].inputs[0].back().more = true;
    Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), "a tick that never ends");
    changed = replay;
    std::swap(changed.rounds[0].checks[3], changed.rounds[0].checks[4]);
    Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), "checksums in another order");
    changed = replay;
    changed.version = "1\n2";
    Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), "a version with a line break");
    changed = replay;
    changed.rounds.resize(10, replay.rounds[0]);
    Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), "too many rounds");
    std::printf("replay_file: %u bytes for 3 rounds, all right\n", static_cast<unsigned>(bytes.size()));
}

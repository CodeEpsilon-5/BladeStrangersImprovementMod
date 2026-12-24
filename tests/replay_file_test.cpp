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

auto MakeReplay() -> bsr::Replay {
    bsr::Replay replay;
    replay.version = "0.6.1";
    for (uint32_t i = 0; i < 3; ++i) {
        bsr::ReplayRound round;
        for (size_t j = 0; j < round.header.size(); ++j) { round.header[j] = static_cast<uint8_t>((j * 7) + i); }
        round.header[0x21] = 9;
        round.header[0x39] = 6;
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
    changed.rounds[2].header[0x39] = 200;
    Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), "a character that doesn't exist");
    changed = replay;
    changed.rounds[0].inputs[0].back().more = true;
    Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), "a tick that never ends");
    changed = replay;
    changed.rounds.resize(65, replay.rounds[0]);
    Check(!bsr::UnpackReplay(bsr::PackReplay(changed)), "too many rounds");
    std::printf("replay_file: %u bytes for 3 rounds, all right\n", static_cast<unsigned>(bytes.size()));
}

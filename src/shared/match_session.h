#pragma once
#include <cstdint>
#include <optional>

namespace bsr {

// Who is in the game's current online match: two fighters and up to two spectators. This is not
// the Steam lobby, which can hold more people than that and doesn't say who does what.
struct MatchSession {
    uint64_t self = 0;
    uint64_t fighters[2] = {};  // Steam ids of P1 and P2, 0 = not known (yet)
    int local_player = -1;      // 0 = P1, 1 = P2, -1 = we are watching
    int spectators = 0;
    // The player we fight against, 0 if there is none.
    auto Opponent() const -> uint64_t { return local_player < 0 ? 0 : fighters[1 - local_player]; }
};
// Nothing outside of a session. Game thread only.
auto CurrentMatchSession() -> std::optional<MatchSession>;
auto OnlineSession() -> bool;  // whether the game has an online session at all

}  // namespace bsr

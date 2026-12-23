#pragma once
#include <cstdint>

namespace bsr {

// Counts the matches each player has won against the other in a room or casual lobby, and shows
// "wins (matches)" next to each player's round-win circles, during the match. It starts over when either player leaves the
// lobby, so both screens agree. The other needn't have the mod. Spectators don't see it.

// Call once when an online match is over. winner: 0 = P1, 1 = P2, -1 = draw.
void MatchWinsCount(int winner);

// For MenuDraw, each frame after LobbyUpdate: whether there is something to show, and drawing it
// (between NewFrame and Render).
auto MatchWinsUpdate() -> bool;
void MatchWinsDraw();

}  // namespace bsr

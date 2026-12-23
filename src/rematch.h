#pragma once

namespace bsr {

// After an online match (not ranked), asks both players whether they want a rematch. If both do,
// the next match starts right there: same players, characters and stage, 0-0. Otherwise the game
// goes on as usual. Only between two players who both have the mod, and never for spectators.
// How it works in the game: docs/rematch.md.
auto RematchInit() -> bool;

// For MenuDraw: whether the question is up, and drawing it (between NewFrame and Render).
auto RematchVisible() -> bool;
void RematchDraw();

}  // namespace bsr

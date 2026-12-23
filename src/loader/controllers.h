#pragma once

namespace bsr {

// Lets a controller that was unplugged during play work again once it is back.
// The game stops asking for a controller after one failed read, and only its F5 key, which does
// nothing online, makes it look again (docs/findings.md, "Controllers").
void ControllersInit();

// Once per drawn frame, on the game's thread, outside its tick.
void ControllersUpdate();

}  // namespace bsr

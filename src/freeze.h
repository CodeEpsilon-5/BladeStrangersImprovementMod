#pragma once
#include <cstdint>
// Records why the game stopped responding, so that a freeze can be explained from the log.
//  - The game stopped drawing (a hang): a separate thread logs where every thread is.
//  - Online, two frames were far apart (a hitch): the time between them is logged.
//  - It still draws but ignores the player: the room screen's state is logged whenever it changes.

namespace bsr {

// `hook_room`: also hook the online room screen (needs the game code to be decrypted).
auto FreezeInit(bool hook_room) -> bool;
void FreezeFrame();  // call once per drawn frame, on the game thread

}  // namespace bsr

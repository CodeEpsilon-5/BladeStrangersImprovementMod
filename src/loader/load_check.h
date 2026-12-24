#pragma once
// Logs files that the game couldn't read, and hitbox data that is incomplete. The game goes on after
// a failed read, and crashes later, when a fighter first needs the missing part.

namespace bsr {
void LoadCheckInit();
// For the crash log: which hitbox data was in use, and whether it changed after it was loaded.
void LoadCheckLogCrash();
}

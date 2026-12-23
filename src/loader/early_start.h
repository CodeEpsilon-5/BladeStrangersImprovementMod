#pragma once

namespace bsr {

// Runs `start` once, on the game's thread, right before the engine gets its first big heap: the code is
// decrypted and nothing uses it yet. Only touches the import table, so it is safe in DllMain.
auto EarlyStartInit(void (*start)()) -> bool;

}  // namespace bsr

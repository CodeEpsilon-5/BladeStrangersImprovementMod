#pragma once
#include <cstdint>
#include <vector>

namespace bsr {

// Gives the engine's big heaps memory that the system watches for writes, so a save can ask
// "which pages changed?" instead of comparing 200 MB. Must run before the engine starts;
// only touches the import table, so it is safe in DllMain. `before_heaps` runs once, right
// before the engine gets its first big heap: the code is decrypted and nothing uses it yet.
bool WatchedMemoryInit(void (*before_heaps)());
// For the log: how that went.
void LogWatchedMemory();

// Whether [addr, addr + size) is watched memory.
bool IsWatched(uintptr_t addr, uint32_t size);

// Appends the pages of this page-aligned range written since the last call for them.
// False if the system couldn't tell; then every page has to be treated as written.
bool TakeWrittenPages(uintptr_t addr, uint32_t size, std::vector<uintptr_t>& out);

}  // namespace bsr

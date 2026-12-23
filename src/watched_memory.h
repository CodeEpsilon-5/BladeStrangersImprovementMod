#pragma once
#include <cstdint>
#include <vector>

namespace bsr {

// Gives the engine's big heaps memory that the system watches for writes, so a save can ask
// "which pages changed?" instead of comparing 200 MB. Must run before the engine starts;
// only touches the import table, so it is safe in DllMain. `before_heaps` runs once, right
// before the engine gets its first big heap: the code is decrypted and nothing uses it yet.
auto WatchedMemoryInit(void (*before_heaps)()) -> bool;
// For the log: how that went.
void LogWatchedMemory();

// Whether [addr, addr + size) is watched memory.
auto IsWatched(uintptr_t addr, uint32_t size) -> bool;

// Appends the pages of this page-aligned range written since the last call with `forget` for them.
// The first write to a page after that is slow, because the system has to notice it.
// False if the system couldn't tell; then every page has to be treated as written.
auto FindWrittenPages(uintptr_t addr, uint32_t size, std::vector<uintptr_t>& out, bool forget) -> bool;

}  // namespace bsr

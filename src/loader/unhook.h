#pragma once
#include <windows.h>

#include <cstdint>

namespace bsr {

// Puts the game's own function back. HookAddress with the same detour then hooks it again. The hook itself
// is kept, because another thread may still be in it, so no other detour can take the function.
auto UnhookAddress(uint32_t rva, void* detour) -> bool;

// The same for every hook whose detour is in this DLL. Returns how many there were.
auto UnhookDll(HMODULE dll) -> uint32_t;

}  // namespace bsr

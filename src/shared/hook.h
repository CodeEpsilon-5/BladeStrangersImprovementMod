#pragma once
#include <cstdint>

namespace bsr {

// Puts `detour` in place of a function of the game, and the way to call the original in `original`.
// `what` is for the log. A function can only be hooked by one detour: another one fails, also from another DLL.
// Only winmm.dll has the library for this: hook_minhook.cpp there, and rollback_link.cpp in bsim_rollback.dll.
auto HookAddress(uint32_t rva, void* detour, void** original, const char* what) -> bool;

template <typename Function>
auto HookGame(uint32_t rva, Function detour, Function* original, const char* what) -> bool {
    return HookAddress(rva, reinterpret_cast<void*>(detour), reinterpret_cast<void**>(original), what);
}

}  // namespace bsr

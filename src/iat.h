#pragma once
#include <windows.h>

#include "log.h"

namespace bsr {

// Replaces one entry of game.exe's import address table.
template <typename T>
bool PatchIat(uint32_t iat_rva, T hook, T* real) {
    auto* slot = reinterpret_cast<T*>(Rva(iat_rva));
    DWORD old;
    if (!VirtualProtect(slot, sizeof(T), PAGE_READWRITE, &old)) return false;
    *real = *slot;
    *slot = hook;
    VirtualProtect(slot, sizeof(T), old, &old);
    return true;
}

}  // namespace bsr

#pragma once
#include <windows.h>

#include "log.h"
#include "pointer.h"

namespace bsr {

// Replaces one entry of game.exe's import address table.
template <typename T>
auto PatchIat(uint32_t iat_rva, T hook, T* real) -> bool {
    auto* slot = AsPointer<T*>(Rva(iat_rva));
    DWORD old;
    if (!VirtualProtect(static_cast<void*>(slot), sizeof(T), PAGE_READWRITE, &old)) { return false; }
    *real = *slot;
    *slot = hook;
    VirtualProtect(static_cast<void*>(slot), sizeof(T), old, &old);
    return true;
}

}  // namespace bsr

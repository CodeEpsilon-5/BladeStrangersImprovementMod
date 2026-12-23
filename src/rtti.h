#pragma once
#include <cstdint>

namespace bsr {

// True if [addr, addr+size) is committed, readable memory.
auto Readable(uintptr_t addr, uint32_t size) -> bool;

// MSVC RTTI: if `obj` points at a C++ object with a vtable from game.exe, returns its
// class name (like ".?AVLCharacter@@"), otherwise nullptr. Never faults.
auto ClassNameOf(uintptr_t obj) -> const char*;
// The same from the vtable alone. Much faster, because it asks Windows nothing.
auto ClassNameOfVtable(uintptr_t vtable) -> const char*;

}  // namespace bsr

#pragma once
#include <cstdint>

namespace bsr {

// True if [addr, addr+size) is committed, readable memory.
bool Readable(uintptr_t addr, uint32_t size);

// MSVC RTTI: if `obj` points at a C++ object with a vtable from game.exe, returns its
// class name (like ".?AVLCharacter@@"), otherwise nullptr. Never faults.
const char* ClassNameOf(uintptr_t obj);
// The same from the vtable alone. Much faster, because it asks Windows nothing.
const char* ClassNameOfVtable(uintptr_t vtable);

}  // namespace bsr

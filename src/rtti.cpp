#include "rtti.h"

#include <windows.h>

#include "log.h"
#include "pointer.h"

namespace bsr {

auto Readable(uintptr_t addr, uint32_t size) -> bool {
    if (addr < 0x10000) return false;
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t end = addr + size;
    if (end < addr) return false;  // wraps around (addr like 0xffffffff)
    while (addr < end) {
        if (!VirtualQuery(AsPointer<void*>(addr), &mbi, sizeof(mbi))) return false;
        if (mbi.State != MEM_COMMIT) return false;
        if (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) return false;
        if (!(mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                             PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
            return false;
        addr = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

static auto InGame(uintptr_t address) -> bool { return address >= GameBase() && address < GameBase() + 0x6EC000; }

auto ClassNameOf(uintptr_t obj) -> const char* {
    return Readable(obj, 4) ? ClassNameOfVtable(*AsPointer<uint32_t*>(obj)) : nullptr;
}

// The whole image of game.exe is readable, so being inside it is enough.
auto ClassNameOfVtable(uintptr_t vtable) -> const char* {
    if (!InGame(vtable - 4) || !InGame(vtable)) return nullptr;
    uintptr_t col = *AsPointer<uint32_t*>(vtable - 4);  // CompleteObjectLocator
    if (!InGame(col) || !InGame(col + 20)) return nullptr;
    if (*AsPointer<uint32_t*>(col) != 0) return nullptr;  // signature 0 on x86
    uintptr_t type_descriptor = *AsPointer<uint32_t*>(col + 12);       // TypeDescriptor
    if (!InGame(type_descriptor) || !InGame(type_descriptor + 12)) return nullptr;
    const char* name = AsPointer<const char*>(type_descriptor + 8);
    if (name[0] != '.' || name[1] != '?') return nullptr;
    return name;
}

}  // namespace bsr

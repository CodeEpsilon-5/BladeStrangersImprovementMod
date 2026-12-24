#include "rtti.h"

#include <windows.h>

#include "addresses.h"
#include "log.h"
#include "pointer.h"

namespace bsr {

// Before a vtable is a pointer to an RTTICompleteObjectLocator, which points to the TypeDescriptor with the name.
constexpr uint32_t kLocatorSize = 20, kLocatorType = 12;
constexpr uint32_t kTypeName = 8, kTypeNameSize = 4;

auto Readable(uintptr_t addr, uint32_t size) -> bool {
    if (addr < addr::kLowestAddress) { return false; }
    MEMORY_BASIC_INFORMATION mbi;
    uintptr_t end = addr + size;
    if (end < addr) {
        return false;  // wraps around (addr like 0xffffffff)
    }
    while (addr < end) {
        if (VirtualQuery(AsPointer<void*>(addr), &mbi, sizeof(mbi)) == 0) { return false; }
        if (mbi.State != MEM_COMMIT) { return false; }
        if ((mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) { return false; }
        if ((mbi.Protect & (PAGE_READONLY | PAGE_READWRITE | PAGE_WRITECOPY | PAGE_EXECUTE_READ |
                            PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) == 0) {
            return false;
        }
        addr = reinterpret_cast<uintptr_t>(mbi.BaseAddress) + mbi.RegionSize;
    }
    return true;
}

static auto InGame(uintptr_t address) -> bool {
    return address >= GameBase() && address < GameBase() + addr::kImageSize;
}

auto ClassNameOf(uintptr_t obj) -> const char* {
    return Readable(obj, 4) ? ClassNameOfVtable(*AsPointer<uint32_t*>(obj)) : nullptr;
}

// The whole image of game.exe is readable, so being inside it is enough.
auto ClassNameOfVtable(uintptr_t vtable) -> const char* {
    if (!InGame(vtable - 4) || !InGame(vtable)) { return nullptr; }
    uintptr_t col = *AsPointer<uint32_t*>(vtable - 4);  // CompleteObjectLocator
    if (!InGame(col) || !InGame(col + kLocatorSize)) { return nullptr; }
    if (*AsPointer<uint32_t*>(col) != 0) {
        return nullptr;  // signature 0 on x86
    }
    uintptr_t type_descriptor = *AsPointer<uint32_t*>(col + kLocatorType);       // TypeDescriptor
    if (!InGame(type_descriptor) || !InGame(type_descriptor + kTypeName + kTypeNameSize)) { return nullptr; }
    const char* name = AsPointer<const char*>(type_descriptor + kTypeName);
    if (name[0] != '.' || name[1] != '?') { return nullptr; }
    return name;
}

}  // namespace bsr

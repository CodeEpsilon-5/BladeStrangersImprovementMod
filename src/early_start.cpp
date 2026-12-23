#include "early_start.h"

#include <windows.h>

#include <utility>

#include "addresses.h"
#include "iat.h"
#include "pointer.h"

namespace bsr {
namespace {

void (*g_start)() = nullptr;
decltype(&GlobalAlloc) g_real_alloc = nullptr;

auto WINAPI AllocHook(UINT flags, SIZE_T size) -> HGLOBAL {
    if (flags == GMEM_FIXED && size >= addr::kMainHeapSize) {
        if (auto* start = std::exchange(g_start, nullptr)) {
            start();
            // The rollback may have hooked the same import just now, and it needs this heap too.
            return (*AsPointer<decltype(&GlobalAlloc)*>(Rva(addr::kIatGlobalAlloc)))(flags, size);
        }
    }
    return g_real_alloc(flags, size);
}

}  // namespace

auto EarlyStartInit(void (*start)()) -> bool {
    g_start = start;
    return PatchIat(addr::kIatGlobalAlloc, &AllocHook, &g_real_alloc);
}

}  // namespace bsr

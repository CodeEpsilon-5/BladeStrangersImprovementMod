#include <windows.h>

#include <MinHook.h>

#include "hook.h"
#include "log.h"
#include "pointer.h"

namespace bsr {

auto HookAddress(uint32_t rva, void* detour, void** original, const char* what) -> bool {
    void* target = AsPointer<void*>(Rva(rva));
    MH_STATUS status = MH_CreateHook(target, detour, original);
    if (status == MH_OK) {
        status = MH_EnableHook(target);
    }
    if (status != MH_OK) {
        Log("%s: hook at %#x failed: %s", what, rva, MH_StatusToString(status));
    }
    return status == MH_OK;
}

}  // namespace bsr

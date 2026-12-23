#include "rollback_link.h"

#include "hook.h"
#include "log.h"

namespace bsr {

const BsimCore* g_core = nullptr;

void LogLine(const char* text) { g_core->log(text); }

auto HookAddress(uint32_t rva, void* detour, void** original, const char* what) -> bool {
    return g_core->hook(rva, detour, original, what) != 0;
}

}  // namespace bsr

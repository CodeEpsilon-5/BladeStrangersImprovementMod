#include <windows.h>

#include <MinHook.h>

#include <map>
#include <mutex>

#include "hook.h"
#include "log.h"
#include "pointer.h"
#include "unhook.h"

namespace bsr {
namespace {

struct Hook {
    void* detour;
    void* original;
    bool active;
};
std::mutex g_hooks_lock;
std::map<uint32_t, Hook> g_hooks;  // by RVA, also the ones that are taken out

}  // namespace

auto HookAddress(uint32_t rva, void* detour, void** original, const char* what) -> bool {
    const std::scoped_lock hold(g_hooks_lock);
    void* target = AsPointer<void*>(Rva(rva));
    MH_STATUS status = MH_OK;
    if (const auto known = g_hooks.find(rva); known != g_hooks.end() && known->second.detour == detour) {
        *original = known->second.original;
    } else {
        status = MH_CreateHook(target, detour, original);
    }
    if (status == MH_OK) {
        g_hooks[rva] = {.detour = detour, .original = *original, .active = false};
        status = MH_EnableHook(target);
        g_hooks[rva].active = status == MH_OK || status == MH_ERROR_ENABLED;
    }
    if (status != MH_OK) {
        Log("%s: hook at %#x failed: %s", what, rva, MH_StatusToString(status));
    }
    return status == MH_OK;
}

namespace {

auto TakeOut(uint32_t rva, Hook& hook) -> bool {
    const MH_STATUS status = MH_DisableHook(AsPointer<void*>(Rva(rva)));
    if (status != MH_OK) {
        Log("hook at %#x can't be taken out: %s", rva, MH_StatusToString(status));
        return false;
    }
    hook.active = false;
    return true;
}

}  // namespace

auto UnhookAddress(uint32_t rva, void* detour) -> bool {
    const std::scoped_lock hold(g_hooks_lock);
    const auto known = g_hooks.find(rva);
    if (known == g_hooks.end() || known->second.detour != detour) {
        Log("hook at %#x can't be taken out: it isn't this one", rva);
        return false;
    }
    return TakeOut(rva, known->second);
}

auto UnhookDll(HMODULE dll) -> uint32_t {
    const std::scoped_lock hold(g_hooks_lock);
    uint32_t count = 0;
    for (auto& [rva, hook] : g_hooks) {
        HMODULE owner = nullptr;
        GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           static_cast<const wchar_t*>(hook.detour), &owner);
        if (hook.active && owner == dll && TakeOut(rva, hook)) {
            ++count;
        }
    }
    return count;
}

}  // namespace bsr

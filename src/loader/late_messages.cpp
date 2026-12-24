#include "late_messages.h"

#include <windows.h>

#include <MinHook.h>

#include <array>
#include <cstdint>
#include <ranges>

#include "addresses.h"
#include "known_session.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

using OnConnection = void(__fastcall*)(uintptr_t manager, void* edx, uintptr_t event);
OnConnection g_orig_on_connection;

// Runs on the network thread. Takes the game's own locks in the game's order, and keeps them during
// the call, so that the match can't disappear in between.
void __fastcall OnConnectionHook(uintptr_t manager, void* edx, uintptr_t event) {
    const uintptr_t shared = *AsPointer<uint32_t*>(Rva(addr::kNetSharedPtr));
    const uintptr_t worker = shared != 0 ? *AsPointer<uint32_t*>(shared + 4) : 0;
    const uint32_t kind = event != 0 ? *AsPointer<uint32_t*>(event + addr::kEventKind) : 0;
    if (worker == 0 || (kind != addr::kEventConnected && kind != addr::kEventDisconnected)) {
        g_orig_on_connection(manager, edx, event);
        return;
    }

    const std::array<CRITICAL_SECTION*, 3> locks = {AsPointer<CRITICAL_SECTION*>(worker + addr::kNetWorkerLock),
                                                    AsPointer<CRITICAL_SECTION*>(manager + addr::kStreamLock),
                                                    AsPointer<CRITICAL_SECTION*>(manager + addr::kSessionListLock)};
    for (auto* lock : locks) { EnterCriticalSection(lock); }
    const bool known = KnowsSession(manager, event);
    if (known) { g_orig_on_connection(manager, edx, event); }
    for (auto* lock : std::views::reverse(locks)) { LeaveCriticalSection(lock); }
    if (!known) {
        Log("online: a player %s a match that we already left; ignored, the game would have crashed",
            kind == addr::kEventConnected ? "connected to" : "disconnected from");
    }
}

}  // namespace

auto LateMessagesInit() -> bool {
    void* target = AsPointer<void*>(Rva(addr::kOnConnection));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&OnConnectionHook),
                                     reinterpret_cast<void**>(&g_orig_on_connection));
    if (status == MH_OK) { status = MH_EnableHook(target); }
    if (status != MH_OK) { Log("online: hook for late messages failed: %s", MH_StatusToString(status)); }
    return status == MH_OK;
}

}  // namespace bsr

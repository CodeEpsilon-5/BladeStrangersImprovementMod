#include "game_tick.h"

#include <cstdint>

#include "addresses.h"
#include "extensions.h"
#include "hook.h"

namespace bsr {
namespace {

using TickFn = void(__fastcall*)(void* self, void* edx);
TickFn g_orig_tick = nullptr;
void* g_app = nullptr;

void __cdecl RunTick() { g_orig_tick(g_app, nullptr); }

void __fastcall TickHook(void* self, void* /*edx*/) {
    g_app = self;
    const BsimExtension* rollback = Rollback();
    if (rollback != nullptr && rollback->around_tick != nullptr) {
        rollback->around_tick(reinterpret_cast<uintptr_t>(self), &RunTick);
    } else {
        RunTick();
    }
}

}  // namespace

auto GameTickInit() -> bool { return HookGame(addr::kAppTick, &TickHook, &g_orig_tick, "game tick"); }

}  // namespace bsr

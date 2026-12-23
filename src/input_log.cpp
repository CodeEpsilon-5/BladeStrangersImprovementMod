#include "input_log.h"

#include <windows.h>

#include <MinHook.h>

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "addresses.h"
#include "log.h"
#include "pointer.h"
#include "rtti.h"

namespace bsr {
namespace {

constexpr int kDevices = 8;
constexpr uint32_t kStateSize = 0x34;

using InputUpdateFn = void(__fastcall*)(void* self, void* edx);
InputUpdateFn g_orig = nullptr;

uint8_t g_last[kDevices][kStateSize];
bool g_have_last[kDevices];
uint32_t g_tick = 0;

void DumpChanges(uintptr_t mgr) {
    for (int i = 0; i < kDevices; ++i) {
        uintptr_t slot = mgr + 0x24 + 4 * i;
        if (!Readable(slot, 4)) return;
        uintptr_t dev = *AsPointer<uint32_t*>(slot);
        if (!dev || !Readable(dev + 0x1E8, 0x28 + 5 * kStateSize)) continue;

        uintptr_t queue = dev + 0x1E8;
        uint32_t write = *AsPointer<uint32_t*>(queue + 0x20);
        uint32_t newest = (write == 0 ? 4 : write - 1);
        const uint8_t* state = AsPointer<const uint8_t*>(queue + 0x28 + newest * kStateSize);

        if (g_have_last[i] && std::memcmp(state, g_last[i], kStateSize) == 0) continue;
        std::memcpy(g_last[i], state, kStateSize);
        g_have_last[i] = true;

        char hex[kStateSize * 3 + 1];
        for (uint32_t byte = 0; byte < kStateSize; ++byte) snprintf(hex + byte * 3, 4, "%02x ", state[byte]);
        const char* cls = ClassNameOf(dev);
        Log("input tick %u dev %d %#x %s: %s", g_tick, i, (unsigned)dev, cls ? cls : "?", hex);
    }
}

void __fastcall Hook(void* self, void* edx) {
    g_orig(self, edx);
    ++g_tick;
    DumpChanges(reinterpret_cast<uintptr_t>(self));
}

}  // namespace

auto InputLogInit() -> bool {
    void* target = AsPointer<void*>(Rva(addr::kInputUpdate));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&Hook),
                                     reinterpret_cast<void**>(&g_orig));
    if (status == MH_OK) status = MH_EnableHook(target);
    if (status != MH_OK) {
        Log("input log hook failed: %s", MH_StatusToString(status));
        return false;
    }
    Log("input logging on (input manager update at rva %#x)", addr::kInputUpdate);
    return true;
}

}  // namespace bsr

#include "input_log.h"

#include <windows.h>

#include <MinHook.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "addresses.h"
#include "log.h"
#include "pointer.h"
#include "rtti.h"

namespace bsr {
namespace {

// Fields of a device: a ring of its newest states.
constexpr uint32_t kQueue = 0x1E8, kQueueWrite = 0x20, kQueueStates = 0x28, kQueueLength = 5;

constexpr int kDevices = 8;
constexpr uint32_t kStateSize = 0x34;

using InputUpdateFn = void(__fastcall*)(void* self, void* edx);
InputUpdateFn g_orig = nullptr;

std::array<std::array<uint8_t, kStateSize>, kDevices> g_last;
std::array<bool, kDevices> g_have_last;
uint32_t g_tick = 0;

void DumpChanges(uintptr_t mgr) {
    for (size_t i = 0; i < kDevices; ++i) {
        uintptr_t slot = mgr + addr::kInputDevicesOffset + (4 * i);
        if (!Readable(slot, 4)) { return; }
        uintptr_t dev = *AsPointer<uint32_t*>(slot);
        if (dev == 0 || !Readable(dev + kQueue, kQueueStates + (kQueueLength * kStateSize))) { continue; }

        uintptr_t queue = dev + kQueue;
        uint32_t write = *AsPointer<uint32_t*>(queue + kQueueWrite);
        uint32_t newest = (write == 0 ? kQueueLength - 1 : write - 1);
        const auto* state = AsPointer<const uint8_t*>(queue + kQueueStates + (newest * kStateSize));

        if (g_have_last[i] && std::memcmp(state, g_last[i].data(), kStateSize) == 0) { continue; }
        std::memcpy(g_last[i].data(), state, kStateSize);
        g_have_last[i] = true;

        std::array<char, (kStateSize * 3) + 1> hex;
        for (uint32_t byte = 0; byte < kStateSize; ++byte) {
            snprintf(hex.data() + (byte * 3), 4, "%02x ", state[byte]);
        }
        const char* cls = ClassNameOf(dev);
        Log("input tick %u dev %zu %#x %s: %s", g_tick, i, (unsigned)dev, cls != nullptr ? cls : "?", hex.data());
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
    if (status == MH_OK) { status = MH_EnableHook(target); }
    if (status != MH_OK) {
        Log("input log hook failed: %s", MH_StatusToString(status));
        return false;
    }
    Log("input logging on (input manager update at rva %#x)", addr::kInputUpdate);
    return true;
}

}  // namespace bsr

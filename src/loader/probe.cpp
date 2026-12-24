#include "probe.h"

#include <windows.h>

#include <MinHook.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <functional>
#include <span>
#include <string>

#include "addresses.h"
#include "log.h"
#include "pointer.h"
#include "rtti.h"

namespace bsr {

namespace {
constexpr size_t kEntrySize = 256;  // longer class names are cut off

constexpr int kMaxKeys = 32;

struct KeyCount {
    uint32_t key;
    uint32_t count;
};

struct Probe {
    const char* name = nullptr;
    uint32_t rva = 0;
    uint32_t calls = 0;
    std::array<KeyCount, kMaxKeys> callers = {};
    std::array<KeyCount, kMaxKeys> thises = {};
};

std::array<Probe, kMaxProbes> g_probes;
CRITICAL_SECTION g_lock;

using KeyCounts = std::array<KeyCount, kMaxKeys>;

void Bump(KeyCounts& table, uint32_t key) {
    for (KeyCount& entry : table) {
        if (entry.key == key) {
            ++entry.count;
            return;
        }
        if (entry.count == 0) {
            entry = {.key = key, .count = 1};
            return;
        }
    }
}

}  // namespace

// Called from the asm stubs with all registers saved.
extern "C" void __cdecl bsr_probe_hit(uint32_t slot, uint32_t ret_addr, uint32_t ecx) {
    EnterCriticalSection(&g_lock);
    Probe& probe = g_probes[slot];
    ++probe.calls;
    Bump(probe.callers, ret_addr);
    Bump(probe.thises, ecx);
    LeaveCriticalSection(&g_lock);
}

// Trampolines back into the original functions, filled by MinHook.
extern "C" { void* g_probe_tramp[kMaxProbes]; }

// One stub per slot:
//   save flags + registers, call bsr_probe_hit(slot, return address, ecx),
//   restore everything, then continue into the original function.
// After pushfd + pushad: [esp+36] = return address, [esp+24] = ecx.
#if defined(_MSC_VER)
#define BSR_PROBE_STUB(i)                                                           \
    extern "C" __declspec(naked) void bsr_probe_stub_##i() {                        \
        __asm { pushfd }                                                            \
        __asm { pushad }                                                            \
        __asm { push dword ptr [esp + 24] }                                         \
        __asm { push dword ptr [esp + 40] }                                         \
        __asm { push i }                                                            \
        __asm { call bsr_probe_hit }                                                \
        __asm { add esp, 12 }                                                       \
        __asm { popad }                                                             \
        __asm { popfd }                                                             \
        __asm { jmp dword ptr [g_probe_tramp + i * 4] }                             \
    }
#else
#define BSR_PROBE_STUB(i)                                                           \
    extern "C" void bsr_probe_stub_##i();                                           \
    asm(".globl _bsr_probe_stub_" #i "\n"                                           \
        "_bsr_probe_stub_" #i ":\n"                                                 \
        "    pushfl\n"                                                              \
        "    pushal\n"                                                              \
        "    pushl 24(%esp)\n"                                                      \
        "    pushl 40(%esp)\n"                                                      \
        "    pushl $" #i "\n"                                                       \
        "    call _bsr_probe_hit\n"                                                 \
        "    addl $12, %esp\n"                                                      \
        "    popal\n"                                                               \
        "    popfl\n"                                                               \
        "    jmp *(_g_probe_tramp + " #i " * 4)\n");
#endif

BSR_PROBE_STUB(0)
BSR_PROBE_STUB(1)
BSR_PROBE_STUB(2) BSR_PROBE_STUB(3) BSR_PROBE_STUB(4) BSR_PROBE_STUB(5) BSR_PROBE_STUB(6) BSR_PROBE_STUB(7)
    BSR_PROBE_STUB(8) BSR_PROBE_STUB(9) BSR_PROBE_STUB(10) BSR_PROBE_STUB(11) BSR_PROBE_STUB(12) BSR_PROBE_STUB(13)
        BSR_PROBE_STUB(14) BSR_PROBE_STUB(15)

            static constexpr std::array<void (*)(), kMaxProbes> kStubs = {
                bsr_probe_stub_0,  bsr_probe_stub_1,  bsr_probe_stub_2,  bsr_probe_stub_3,
                bsr_probe_stub_4,  bsr_probe_stub_5,  bsr_probe_stub_6,  bsr_probe_stub_7,
                bsr_probe_stub_8,  bsr_probe_stub_9,  bsr_probe_stub_10, bsr_probe_stub_11,
                bsr_probe_stub_12, bsr_probe_stub_13, bsr_probe_stub_14, bsr_probe_stub_15,
};

void ProbeInit() { InitializeCriticalSection(&g_lock); }

auto ProbeAdd(const char* name, uint32_t rva) -> bool {
    for (size_t i = 0; i < kMaxProbes; ++i) {
        if (g_probes[i].name != nullptr) { continue; }
        void* target = AsPointer<void*>(Rva(rva));
        MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(kStubs[i]), &g_probe_tramp[i]);
        if (status == MH_OK) { status = MH_EnableHook(target); }
        if (status != MH_OK) {
            Log("probe %s at rva %#x failed: %s", name, rva, MH_StatusToString(status));
            return false;
        }
        g_probes[i].name = name;
        g_probes[i].rva = rva;
        Log("probe %zu: %s at rva %#x (address %#x)", i, name, rva, (unsigned)Rva(rva));
        return true;
    }
    Log("no free probe slot for %s", name);
    return false;
}

static void PrintTop(const char* label, KeyCounts sorted, bool as_rva) {
    std::ranges::sort(sorted, std::ranges::greater{}, &KeyCount::count);
    std::string line = std::string("      ") + label + ":";
    for (const auto& [key, count] : std::span(sorted).first(5)) {
        if (count == 0) { break; }
        std::array<char, kEntrySize> entry;
        if (as_rva && key >= GameBase() && key < GameBase() + addr::kImageSize) {
            snprintf(entry.data(), entry.size(), " rva %#x x%u", ToRva(key), count);
        } else if (const char* cls = ClassNameOf(key)) {
            snprintf(entry.data(), entry.size(), " %#x(%.200s) x%u", key, cls, count);
        } else {
            snprintf(entry.data(), entry.size(), " %#x x%u", key, count);
        }
        line += entry.data();
    }
    Log("%s", line.c_str());
}

void ProbeReport() {
    EnterCriticalSection(&g_lock);
    for (auto& probe : g_probes) {
        if (probe.name == nullptr) { continue; }
        Log("  %-24s %6u calls/s", probe.name, probe.calls);
        if (probe.calls != 0) {
            PrintTop("callers (return address)", probe.callers, true);
            PrintTop("this (ecx)", probe.thises, true);
        }
        probe.calls = 0;
        probe.callers.fill({});
        probe.thises.fill({});
    }
    LeaveCriticalSection(&g_lock);
}

}  // namespace bsr

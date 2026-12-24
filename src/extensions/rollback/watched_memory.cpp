#include "watched_memory.h"
#include <array>

#include <windows.h>

#include "addresses.h"
#include "iat.h"
#include "import.h"
#include "log.h"
#include "pointer.h"
#include "units.h"

namespace bsr {
namespace {

constexpr uint32_t kPageBytes = 4096;

// The engine asks for its heaps with four GlobalAlloc calls in WinMain (0x69B01C): Main
// 96 MB, Device Heap 832 MB, BGM 64 MB, RANI Anime Data 384 MB. We save the first two.
constexpr SIZE_T kMain = addr::kMainHeapSize, kDevice = 0x34000000, kSlack = 0x1000;

struct Area {
    uintptr_t base = 0;
    SIZE_T size = 0;
};
std::array<Area, 4> g_areas;
size_t g_area_count = 0;

decltype(&GlobalAlloc) g_real_alloc = nullptr;
decltype(&GlobalFree) g_real_free = nullptr;

using GetWriteWatchFn = UINT(WINAPI*)(DWORD, PVOID, SIZE_T, PVOID*, ULONG_PTR*, LPDWORD);
GetWriteWatchFn g_get_write_watch = nullptr;

auto Wants(SIZE_T n) -> bool { return (n >= kMain && n < kMain + kSlack) || (n >= kDevice && n < kDevice + kSlack); }

auto WINAPI AllocHook(UINT flags, SIZE_T size) -> HGLOBAL {
    if (flags == GMEM_FIXED && Wants(size) && g_area_count < g_areas.size()) {
        void* memory = VirtualAlloc(nullptr, size, MEM_RESERVE | MEM_COMMIT | MEM_WRITE_WATCH, PAGE_READWRITE);
        if (memory != nullptr) {
            g_areas[g_area_count++] = {.base = reinterpret_cast<uintptr_t>(memory), .size = size};
            Log("memory: %zu MB heap is watched for writes, at %p", size_t(size / kMegabyte), memory);
            return memory;
        }
        Log("memory: no write watching for a %zu MB heap (error %lu)", size_t(size / kMegabyte), GetLastError());
    }
    return g_real_alloc(flags, size);
}

auto WINAPI FreeHook(HGLOBAL memory) -> HGLOBAL {
    for (size_t i = 0; i < g_area_count; ++i) {
        if (memory == nullptr || g_areas[i].base != reinterpret_cast<uintptr_t>(memory)) { continue; }
        g_areas[i] = {};
        VirtualFree(memory, 0, MEM_RELEASE);
        return nullptr;
    }
    return g_real_free(memory);
}

}  // namespace

auto WatchedMemoryInit() -> bool {
    g_get_write_watch = ImportedFunction<GetWriteWatchFn>(GetModuleHandleA("kernel32.dll"), "GetWriteWatch");
    if (g_get_write_watch == nullptr) { return false; }
    return PatchIat(addr::kIatGlobalFree, &FreeHook, &g_real_free) &&
           PatchIat(addr::kIatGlobalAlloc, &AllocHook, &g_real_alloc);
}

void LogWatchedMemory() {
    if (g_get_write_watch == nullptr) {
        Log("memory: this system has no GetWriteWatch, saves will be slow");
    } else if (*AsPointer<void**>(Rva(addr::kIatGlobalAlloc)) != reinterpret_cast<void*>(&AllocHook)) {
        Log("memory: the GlobalAlloc hook was undone, saves will be slow");
    }
}

auto IsWatched(uintptr_t addr, uint32_t size) -> bool {
    for (size_t i = 0; i < g_area_count; ++i) {
        if (g_areas[i].base != 0 && addr >= g_areas[i].base && addr + size <= g_areas[i].base + g_areas[i].size) {
            return true;
        }
    }
    return false;
}

auto FindWrittenPages(uintptr_t addr, uint32_t size, std::vector<uintptr_t>& out, bool forget) -> bool {
    static_assert(sizeof(uintptr_t) == sizeof(PVOID));
    constexpr UINT kReset = 1;  // WRITE_WATCH_FLAG_RESET
    size_t before = out.size();
    ULONG_PTR count = size / kPageBytes;
    DWORD granularity = 0;
    out.resize(before + count);
    if (g_get_write_watch(forget ? kReset : 0, AsPointer<void*>(addr), size, reinterpret_cast<PVOID*>(&out[before]),
                          &count, &granularity) != 0) {
        out.resize(before);
        return false;
    }
    out.resize(before + count);
    return granularity == kPageBytes;
}

}  // namespace bsr

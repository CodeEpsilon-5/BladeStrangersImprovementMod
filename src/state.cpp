#include "state.h"

#include <windows.h>

#include <MinHook.h>

#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "addresses.h"
#include "copy_around.h"
#include "graphics.h"
#include "iat.h"
#include "online.h"
#include "online_round.h"
#include "inputs.h"
#include "lock.h"
#include "log.h"
#include "page_store.h"
#include "pointer.h"
#include "rtti.h"
#include "sound_refs.h"
#include "sounds.h"
#include "voices.h"
#include "watched_memory.h"
#include <cstdio>
#if BSR_TESTS
#include "netplay.h"
#include "rng_trace.h"
#include "stress.h"
#include "synctest.h"
#include "watch.h"
#endif

namespace bsr {
namespace {

// ---------------------------------------------------------------------------
// Heap tracking
// ---------------------------------------------------------------------------

struct Block {
    uint32_t size;
    uint32_t thread;
    uint32_t seq;   // allocation order, to tell blocks made after a save
    uintptr_t heap; // the rrlib heap object, or 0 for the CRT heap
};

DWORD g_game_thread = 0;
#if BSR_TESTS
bool g_checks = false;  // ini [state] checks=1: slow self-checks on every save and load
#else
constexpr bool g_checks = false;
#endif
CRITICAL_SECTION g_heap_lock;
std::unordered_map<uintptr_t, Block> g_blocks;
uint32_t g_seq = 0;
std::vector<uintptr_t> g_heaps_seen;  // engine heap objects, in order first seen
// The game's CRT heap handle lives in game.exe and is set during CRT startup.
inline auto IsCrtHeap(HANDLE heap) -> bool { return heap == *AsPointer<HANDLE*>(Rva(addr::kCrtHeapHandle)); }

decltype(&HeapAlloc) g_real_alloc = nullptr;
decltype(&HeapFree) g_real_free = nullptr;
decltype(&HeapReAlloc) g_real_realloc = nullptr;

auto InAudio() -> bool;
void AudioForgetRaw(uintptr_t raw);
auto WINAPI HookAlloc(HANDLE heap, DWORD flags, SIZE_T size) -> LPVOID {
    LPVOID block = g_real_alloc(heap, flags, size);
    if (block && IsCrtHeap(heap) && !InAudio()) {
        EnterCriticalSection(&g_heap_lock);
        g_blocks[reinterpret_cast<uintptr_t>(block)] = {static_cast<uint32_t>(size),
                                                        GetCurrentThreadId(), ++g_seq, 0};
        LeaveCriticalSection(&g_heap_lock);
    }
    return block;
}

auto WINAPI HookFree(HANDLE heap, DWORD flags, LPVOID block) -> BOOL {
    if (block && IsCrtHeap(heap)) {
        EnterCriticalSection(&g_heap_lock);
        g_blocks.erase(reinterpret_cast<uintptr_t>(block));
        AudioForgetRaw(reinterpret_cast<uintptr_t>(block));
        LeaveCriticalSection(&g_heap_lock);
    }
    return g_real_free(heap, flags, block);
}

auto WINAPI HookReAlloc(HANDLE heap, DWORD flags, LPVOID block, SIZE_T size) -> LPVOID {
    LPVOID moved = g_real_realloc(heap, flags, block, size);
    if (moved && IsCrtHeap(heap)) {
        EnterCriticalSection(&g_heap_lock);
        g_blocks.erase(reinterpret_cast<uintptr_t>(block));
        g_blocks[reinterpret_cast<uintptr_t>(moved)] = {static_cast<uint32_t>(size),
                                                        GetCurrentThreadId(), ++g_seq, 0};
        LeaveCriticalSection(&g_heap_lock);
    }
    return moved;
}

// ---------------------------------------------------------------------------
// Audio separation
//
// XAudio2 runs on its own thread and calls back into game objects (voice callbacks
// such as XAudio2Implementer). If those live in a heap we roll back, a load breaks
// them. Every sound manager function holds the sound manager's lock, so: while the
// current thread holds that lock, engine-heap allocations are redirected to a private
// heap that save/load never touch.
// ---------------------------------------------------------------------------

DWORD g_tls_audio = TLS_OUT_OF_INDEXES;  // per-thread depth inside the sound lock
std::unordered_map<uintptr_t, std::pair<uintptr_t, uint32_t>> g_audio_blocks;  // user -> (raw, size)
size_t g_audio_live_bytes = 0;
uint32_t g_audio_allocs = 0;

decltype(&EnterCriticalSection) g_real_enter = nullptr;
decltype(&LeaveCriticalSection) g_real_leave = nullptr;

auto SoundLock() -> uintptr_t {
    uintptr_t mgr = *AsPointer<uint32_t*>(Rva(addr::kSoundManagerPtr));
    return mgr ? mgr + addr::kSoundManagerLockOffset : 0;
}

// Every critical section the game has entered. Locks must keep their live state across a
// load: restoring an old LockCount/OwningThread corrupts them for the other threads.
constexpr uint32_t kCsSlots = 8192;
volatile LONG g_cs_table[kCsSlots];
constexpr LONG kCsDeleted = 1;  // slot of a deleted lock: reusable, but lookups go past it
auto CsSlot(uintptr_t section, uint32_t attempt) -> volatile LONG* {
    uint32_t hash = (uint32_t(section) * 2654435761u) >> 19;  // 13 bits
    return &g_cs_table[(hash + attempt) & (kCsSlots - 1)];
}
void RecordCs(uintptr_t section) {
    volatile LONG* reusable = nullptr;
    for (uint32_t i = 0; i < 64; ++i) {
        volatile LONG* slot = CsSlot(section, i);
        LONG current = *slot;
        if (current == LONG(section)) return;
        if (current == kCsDeleted && !reusable) reusable = slot;
        if (current != 0) continue;
        if (reusable && InterlockedCompareExchange(reusable, LONG(section), kCsDeleted) == kCsDeleted) return;
        if (InterlockedCompareExchange(slot, LONG(section), 0) == 0 || *slot == LONG(section)) return;
    }
    if (reusable) InterlockedCompareExchange(reusable, LONG(section), kCsDeleted);
}

decltype(&DeleteCriticalSection) g_real_delete_cs = nullptr;
void WINAPI HookDeleteCs(LPCRITICAL_SECTION section) {
    for (uint32_t i = 0; i < 64; ++i) {
        volatile LONG* slot = CsSlot(reinterpret_cast<uintptr_t>(section), i);
        if (*slot == 0) break;
        InterlockedCompareExchange(slot, kCsDeleted, reinterpret_cast<LONG>(section));
    }
    g_real_delete_cs(section);
}

// Whether these bytes are really a lock that lives at `addr`. The table alone isn't proof:
// an object can be freed without deleting its lock, and its memory then holds other data.
LockStyle g_lock_style = LockStyle::kCountsUp;
auto LooksLikeLock(const CRITICAL_SECTION& section, uintptr_t addr) -> bool {
    uintptr_t dbg = reinterpret_cast<uintptr_t>(section.DebugInfo);
    bool has_debug = dbg != 0 && dbg != uintptr_t(-1);
    if (has_debug && (!Readable(dbg, 8) || AsPointer<const uint32_t*>(dbg)[1] != addr)) return false;
    return IsLock(FieldsOf(section), g_lock_style);
}

void WINAPI HookEnter(LPCRITICAL_SECTION section) {
    RecordCs(reinterpret_cast<uintptr_t>(section));
    g_real_enter(section);
    if (reinterpret_cast<uintptr_t>(section) == SoundLock()) {
        uintptr_t depth = reinterpret_cast<uintptr_t>(TlsGetValue(g_tls_audio));
        TlsSetValue(g_tls_audio, AsPointer<void*>(depth + 1));
    }
}

void WINAPI HookLeave(LPCRITICAL_SECTION section) {
    if (reinterpret_cast<uintptr_t>(section) == SoundLock()) {
        uintptr_t depth = reinterpret_cast<uintptr_t>(TlsGetValue(g_tls_audio));
        if (depth) TlsSetValue(g_tls_audio, AsPointer<void*>(depth - 1));
    }
    g_real_leave(section);
}

auto InAudio() -> bool {
    return g_tls_audio != TLS_OUT_OF_INDEXES && TlsGetValue(g_tls_audio) != nullptr;
}

// Audio blocks come from the game's own CRT malloc, laid out exactly like the engine's
// fallback path in its global new (0x69CAF0): user = (raw + 7) & ~3, raw stored at
// user[-1]. The engine's global delete (0x69CB50) sees a pointer outside every heap and
// frees it with free(user[-1]), so it handles these blocks correctly on its own.
using CrtMallocFn = void*(__cdecl*)(size_t);
using CrtFreeFn = void(__cdecl*)(void*);

auto AudioAlloc(uint32_t size, uint32_t align) -> void* {
    auto crt_malloc = AsPointer<CrtMallocFn>(Rva(addr::kCrtMalloc));
    if (align > 4) size += align;  // the engine only asks for 4 in practice; stay safe
    uintptr_t raw = reinterpret_cast<uintptr_t>(crt_malloc(size + 8));
    if (!raw) return nullptr;
    uintptr_t user = (raw + 7) & ~uintptr_t(3);
    if (align > 4) user = (user + align - 1) & ~uintptr_t(align - 1);
    AsPointer<uint32_t*>(user)[-1] = static_cast<uint32_t>(raw);
    std::memset(AsPointer<void*>(user), 0, size);
    EnterCriticalSection(&g_heap_lock);
    g_audio_blocks[user] = {raw, size};
    g_audio_live_bytes += size;
    ++g_audio_allocs;
    LeaveCriticalSection(&g_heap_lock);
    return AsPointer<void*>(user);
}

// Frees p if it came from the audio heap. Returns false if it didn't.
auto AudioFree(void* block) -> bool {
    EnterCriticalSection(&g_heap_lock);
    auto entry = g_audio_blocks.find(reinterpret_cast<uintptr_t>(block));
    if (entry == g_audio_blocks.end()) {
        LeaveCriticalSection(&g_heap_lock);
        return false;
    }
    uintptr_t raw = entry->second.first;
    g_audio_live_bytes -= entry->second.second;
    g_audio_blocks.erase(entry);
    LeaveCriticalSection(&g_heap_lock);
    AsPointer<CrtFreeFn>(Rva(addr::kCrtFree))(AsPointer<void*>(raw));
    return true;
}

// Called when the CRT frees `raw` (the engine's delete frees audio blocks that way).
void AudioForgetRaw(uintptr_t raw) {
    for (uintptr_t user = raw + 4; user <= raw + 8; ++user) {
        auto entry = g_audio_blocks.find(user);
        if (entry != g_audio_blocks.end() && entry->second.first == raw) {
            g_audio_live_bytes -= entry->second.second;
            g_audio_blocks.erase(entry);
            return;
        }
    }
}

auto AudioSize(void* block) -> uint32_t {
    EnterCriticalSection(&g_heap_lock);
    auto entry = g_audio_blocks.find(reinterpret_cast<uintptr_t>(block));
    uint32_t size = entry == g_audio_blocks.end() ? 0 : entry->second.second;
    LeaveCriticalSection(&g_heap_lock);
    return size;
}

// The engine's own heaps (RFixedSizeHeap / RFreeSizeHeap, dlmalloc-style arenas carved
// out at startup: "Main", "Device Heap", "RANI Anime Data", ...). Most game objects
// live here, not in the CRT heap.
using RAllocFn = void*(__fastcall*)(void* self, void* edx, uint32_t size, uint32_t align);
using RFreeFn = void(__fastcall*)(void* self, void* edx, void* block);
using RReallocFn = void*(__fastcall*)(void* self, void* edx, void* block, uint32_t size, uint32_t align);
RAllocFn g_fixed_alloc = nullptr, g_free_alloc = nullptr;
RFreeFn g_fixed_free = nullptr, g_free_free = nullptr;
RReallocFn g_fixed_realloc = nullptr;

void BlockChanges(uintptr_t addr, const Block* now);
void Track(void* self, void* block, uint32_t size) {
    EnterCriticalSection(&g_heap_lock);
    if (std::find(g_heaps_seen.begin(), g_heaps_seen.end(), uintptr_t(self)) == g_heaps_seen.end())
        g_heaps_seen.push_back(uintptr_t(self));
    Block info{size, GetCurrentThreadId(), ++g_seq, reinterpret_cast<uintptr_t>(self)};
    BlockChanges(reinterpret_cast<uintptr_t>(block), &info);
    g_blocks[reinterpret_cast<uintptr_t>(block)] = info;
    LeaveCriticalSection(&g_heap_lock);
}
auto BlockSize(void* block, uint32_t* seq) -> uint32_t {
    EnterCriticalSection(&g_heap_lock);
    auto entry = g_blocks.find(reinterpret_cast<uintptr_t>(block));
    uint32_t size = entry == g_blocks.end() ? 0 : entry->second.size;
    if (size) *seq = entry->second.seq;
    LeaveCriticalSection(&g_heap_lock);
    return size;
}
void Untrack(void* block) {
    EnterCriticalSection(&g_heap_lock);
    BlockChanges(reinterpret_cast<uintptr_t>(block), nullptr);
    g_blocks.erase(reinterpret_cast<uintptr_t>(block));
    LeaveCriticalSection(&g_heap_lock);
}

void GameStack(void* frame, char* buf, size_t cap);

// Memory that loads leave alone (KeepBlocksLive). `seq` tells whether it's still the same block.
struct Kept {
    KeptBlock what;
    uint32_t seq;
};
std::vector<Kept> g_kept;  // under g_heap_lock
volatile LONG g_keeping = 0;
// What other threads did with engine memory meanwhile: call stack -> how often.
std::map<std::string, uint32_t> g_other_threads;
uint32_t g_other_thread_calls = 0;
bool g_allocate_outside = false;  // game thread only

// Whether this is another thread than the game's during an online round. A load would take
// back its allocations while it still uses them, so they have to come from elsewhere.
auto OtherThreadOnline(const char* what, void* frame) -> bool {
    if (!g_keeping || GetCurrentThreadId() == g_game_thread) return false;
    EnterCriticalSection(&g_heap_lock);
    if (++g_other_thread_calls <= 500) {  // following the stack is slow
        char buf[200];
        GameStack(frame, buf, sizeof(buf));
        ++g_other_threads[std::string(what) + buf];
    }
    LeaveCriticalSection(&g_heap_lock);
    return true;
}

// The game's own thread, while it works for the network thread.
auto OutsideSaves() -> bool { return g_allocate_outside && g_keeping && GetCurrentThreadId() == g_game_thread; }

// Their frees wait for the end of the round, so that only the game's thread changes the engine's
// heaps while states are saved and loaded.
struct LateFree {
    void* heap;
    void* p;
    uint32_t seq;
    void(__fastcall* free)(void*, void*, void*);
};
std::vector<LateFree> g_late_frees;  // under g_heap_lock
auto FreeLater(void* self, void* block, void(__fastcall* free)(void*, void*, void*), void* frame) -> bool {
    if (!OtherThreadOnline("free of saved memory", frame)) return false;
    EnterCriticalSection(&g_heap_lock);
    bool later = g_keeping;
    if (later) {
        auto entry = g_blocks.find(reinterpret_cast<uintptr_t>(block));
        g_late_frees.push_back({self, block, entry == g_blocks.end() ? 0 : entry->second.seq, free});
    }
    LeaveCriticalSection(&g_heap_lock);
    return later;
}

// The network thread's work, once per tick, takes references to objects of the match and gives
// them back. A state saved or loaded in the middle of that would have wrong reference counts,
// and the object would be deleted too early. So they take turns.
CRITICAL_SECTION g_network_turn;
void(__fastcall* g_network_step)(void*, void*) = nullptr;
double g_turn_longest = 0, g_turn_last = 0;
uint32_t g_turn_missed = 0;
void __fastcall NetworkStepHook(void* self, void* edx) {
    EnterCriticalSection(&g_network_turn);
    g_network_step(self, edx);
    LeaveCriticalSection(&g_network_turn);
}
class NetworkTurn {
public:
    explicit NetworkTurn(double patience_ms = 100) {
        g_turn_last = 0;
        if (!g_network_step || !g_keeping) return;
        const double start = NowMs();
        // It never waits for this thread for long, but if it did, neither would go on.
        while (!(taken_ = TryEnterCriticalSection(&g_network_turn)) && NowMs() - start < patience_ms) Sleep(0);
        missed_ = !taken_;
        g_turn_last = NowMs() - start;
        g_turn_longest = std::max(g_turn_longest, g_turn_last);
    }
    ~NetworkTurn() {
        if (taken_) LeaveCriticalSection(&g_network_turn);
    }
    auto missed() const -> bool { return missed_; }

private:
    bool taken_ = false, missed_ = false;
};

auto __fastcall FixedAlloc(void* self, void* edx, uint32_t size, uint32_t align) -> void* {
    if (InAudio() || OutsideSaves() || OtherThreadOnline("alloc", __builtin_frame_address(0))) return AudioAlloc(size, align);
    void* block = g_fixed_alloc(self, edx, size, align);
    if (block) Track(self, block, size);
    return block;
}
// After a load, log which C++ objects get freed (and by whom) for a few seconds.
volatile LONG g_trace_frees = 0;  // remaining log lines
uint32_t g_trace_until_tick = 0;
uint32_t g_last_load_tick = 0;
uint32_t g_tick = 0;
auto HeapName(uintptr_t heap) -> const char*;
// Game-code return addresses (as RVAs) along the EBP chain starting at `frame`.
void GameStack(void* frame, char* buf, size_t cap) {
    int found = 0, len = 0;
    buf[0] = 0;
    uint32_t code_begin = GameBase() + 0x1000, code_end = GameBase() + 0x44E000;
    auto* frame_pointer = static_cast<uint32_t*>(frame);
    for (int depth = 0; depth < 48 && found < 14; ++depth) {
        if (!Readable(reinterpret_cast<uintptr_t>(frame_pointer), 8)) break;
        uint32_t ret = frame_pointer[1];
        if (ret >= code_begin && ret < code_end) {
            len += snprintf(buf + len, cap - len, " %06x", ret - GameBase());
            ++found;
        }
        auto* next = AsPointer<uint32_t*>(frame_pointer[0]);
        if (next <= frame_pointer ||
            reinterpret_cast<uintptr_t>(next) - reinterpret_cast<uintptr_t>(frame_pointer) > 0x100000)
            break;
        frame_pointer = next;
    }
}

// dlmalloc aborts the game on a bad free (double free). Catch those first: log who did it
// and skip the free (leaking the block is harmless for a test).
volatile LONG g_bad_free_logs = 40;
auto BadFree(void* self, void* block) -> bool {
    uintptr_t heap = reinterpret_cast<uintptr_t>(self);
    uintptr_t base = *AsPointer<uint32_t*>(heap + 0x34);
    uint32_t size = *AsPointer<uint32_t*>(heap + 0x38);
    uintptr_t address = reinterpret_cast<uintptr_t>(block);
    if (address < base + 16 || address >= base + size) return false;  // not in the arena: let dlmalloc decide
    uint32_t head = *AsPointer<uint32_t*>(address - 4);
    if (head & 2) return false;  // chunk in use: a normal free
    if (InterlockedDecrement(&g_bad_free_logs) >= 0) {
        char buf[200];
        GameStack(__builtin_frame_address(0), buf, sizeof(buf));
        Log("  BAD FREE (chunk already free) tick %u thread %lu: %p head %#x heap %s |%s", g_tick,
            GetCurrentThreadId(), block, head, HeapName(heap), buf);
    }
    return true;
}

uint32_t g_trace_seq = 0;  // only blocks that already existed at the save
auto BlockSize(void* block, uint32_t* seq) -> uint32_t;
void TraceFree(void* block) {
    if (g_trace_frees <= 0 || g_tick > g_trace_until_tick) return;
    uint32_t seq = 0;
    uint32_t size = BlockSize(block, &seq);
    if (!size || seq > g_trace_seq) return;
    const char* cls = ClassNameOf(reinterpret_cast<uintptr_t>(block));
    if (!cls && size < 1024) return;
    if (InterlockedDecrement(&g_trace_frees) < 0) return;
    char buf[200];
    GameStack(__builtin_frame_address(0), buf, sizeof(buf));
    Log("  free tick %u thread %lu: %p %u bytes %s |%s", g_tick, GetCurrentThreadId(), block, size,
        cls ? cls : "-", buf);
}

void __fastcall FixedFree(void* self, void* edx, void* block) {
    if (block && BadFree(self, block)) return;
    if (block) TraceFree(block);
    if (block && AudioFree(block)) return;
    if (block && FreeLater(self, block, &FixedFree, __builtin_frame_address(0))) return;
    if (block) Untrack(block);
    g_fixed_free(self, edx, block);
}
auto __fastcall FixedRealloc(void* self, void* edx, void* block, uint32_t size, uint32_t align) -> void* {
    if (uint32_t old = block ? AudioSize(block) : 0) {
        // Block lives in the audio heap: keep it there.
        void* moved = AudioAlloc(size, align);
        if (moved) {
            std::memcpy(moved, block, std::min(old, size));
            AudioFree(block);
        }
        return moved;
    }
    if (InAudio() && !block) return AudioAlloc(size, align);
    if (OtherThreadOnline("realloc", __builtin_frame_address(0))) {
        uint32_t seq = 0, old = block ? BlockSize(block, &seq) : 0;
        void* moved = AudioAlloc(size, align);
        if (moved && old) {
            std::memcpy(moved, block, std::min(old, size));
            FixedFree(self, edx, block);
        }
        return moved;
    }
    void* moved = g_fixed_realloc(self, edx, block, size, align);
    if (moved) {
        if (block) Untrack(block);
        Track(self, moved, size);
    }
    return moved;
}
auto __fastcall FreeSizeAlloc(void* self, void* edx, uint32_t size, uint32_t align) -> void* {
    if (InAudio() || OutsideSaves() || OtherThreadOnline("alloc", __builtin_frame_address(0))) return AudioAlloc(size, align);
    void* block = g_free_alloc(self, edx, size, align);
    if (block) Track(self, block, size);
    return block;
}
void __fastcall FreeSizeFree(void* self, void* edx, void* block) {
    if (block && BadFree(self, block)) return;
    if (block) TraceFree(block);
    if (block && AudioFree(block)) return;
    if (block && FreeLater(self, block, &FreeSizeFree, __builtin_frame_address(0))) return;
    if (block) Untrack(block);
    g_free_free(self, edx, block);
}

template <typename T>
auto Hook(uint32_t rva, T detour, T* orig, const char* name) -> bool {
    void* target = AsPointer<void*>(Rva(rva));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(detour),
                                     reinterpret_cast<void**>(orig));
    if (status == MH_OK) status = MH_EnableHook(target);
    if (status != MH_OK) Log("state: hook %s failed: %s", name, MH_StatusToString(status));
    return status == MH_OK;
}

// ---------------------------------------------------------------------------
// Saves
//
// The memory itself is in a PageStore: .data, the Main arena, and the Device Heap arena
// without the insides of big (texture) blocks. Whole arenas, allocator bookkeeping
// included, so that blocks freed after a save come back and newer ones disappear.
// ---------------------------------------------------------------------------

uintptr_t g_data_start = 0;
uint32_t g_data_size = 0;
uintptr_t g_app = 0;
bool g_verbose = true;  // log every save and load in detail (off while saving every tick)

constexpr uint32_t kNoBlock = 0xFFFFFFFF;  // Block::size of "there was no block here"

struct SaveInfo {
    uint32_t tick = 0;
    uint32_t seq = 0;
    uint32_t number = 0;  // counts saves, never reused
    std::vector<uint8_t> app;     // the GameApp fields we restore
    uint32_t tick_counter = 0;    // GameApp+0x50
    LineWait line_wait;
    std::vector<uint32_t> frame;  // WinMain's stack frame (engine singletons)
    std::vector<uintptr_t> sounds;  // the sound data that was playing
    std::vector<uintptr_t> sound_refs;  // the references to it (sound_refs.h)
    // Our block table before each change made after this save, first change per address.
    std::unordered_map<uintptr_t, Block> blocks_before;
};
std::deque<SaveInfo> g_saves;  // same order as the saves in g_store, newest last
PageStore g_store;

struct Arena {
    uintptr_t heap = 0;
    size_t region = 0;       // in g_store
    uintptr_t first = 0;     // address of the region's first page
    uintptr_t tracked_end = 0;
    uint32_t max_block = 0;  // the insides of bigger blocks are not saved
    bool watched = false;
    std::vector<Range> runs;  // page ranges to ask the system about
    std::map<uintptr_t, uint32_t> big;  // current blocks over max_block
    std::vector<Range> freed;           // big blocks that went away: that memory counts now
};
std::vector<Arena> g_arenas;

auto HeapName(uintptr_t heap) -> const char* {
    if (!heap) return "CRT";
    // RHeap stores its name (max 15 chars) at +0x20.
    const char* name = AsPointer<const char*>(heap + 0x20);
    return name[0] ? name : "?";
}

// From bsrollback.ini: "Name" or "Name:KB" (KB = biggest block saved in that heap).
char g_arena_heaps[256] = "Main:1048576,Device Heap:256";
auto ArenaEntry(uintptr_t heap, uint32_t* max_block) -> bool {
    const char* name = HeapName(heap);
    size_t len = std::strlen(name);
    for (const char* item = g_arena_heaps; *item;) {
        const char* comma = std::strchr(item, ',');
        size_t item_length = comma ? size_t(comma - item) : std::strlen(item);
        const char* colon = static_cast<const char*>(std::memchr(item, ':', item_length));
        size_t name_len = colon ? size_t(colon - item) : item_length;
        if (name_len == len && std::strncmp(item, name, len) == 0) {
            *max_block = colon ? uint32_t(atoi(colon + 1)) * 1024u : 1u << 30;
            return true;
        }
        if (!comma) break;
        item = comma + 1;
    }
    return false;
}

// Called with g_heap_lock held, before every change to g_blocks. `now` is nullptr for a free.
void BlockChanges(uintptr_t addr, const Block* now) {
    if (g_saves.empty()) return;
    auto entry = g_blocks.find(addr);
    const Block* was = entry == g_blocks.end() ? nullptr : &entry->second;
    for (auto& arena : g_arenas) {
        if (!((was && was->heap == arena.heap) || (now && now->heap == arena.heap))) continue;
        g_saves.back().blocks_before.try_emplace(addr, was ? *was : Block{kNoBlock, 0, 0, 0});
        if (was && was->size > arena.max_block && arena.big.erase(addr)) arena.freed.push_back({addr, was->size});
        if (now && now->size > arena.max_block) arena.big[addr] = now->size;
        return;
    }
}

// RFixedSizeHeap layout: +0x08 lock, +0x34 arena base, +0x38 arena size, +0x3C mspace.
// dlmalloc mstate: +0x18 top chunk.
auto HeapLock(uintptr_t heap) -> CRITICAL_SECTION* { return AsPointer<CRITICAL_SECTION*>(heap + 0x8); }

auto ArenaExtent(uintptr_t heap, uintptr_t* begin, uintptr_t* end) -> bool {
    uintptr_t base = *AsPointer<uint32_t*>(heap + 0x34);
    uint32_t size = *AsPointer<uint32_t*>(heap + 0x38);
    uintptr_t mspace = *AsPointer<uint32_t*>(heap + 0x3C);
    if (!base || !size || mspace < base || mspace >= base + size) return false;
    uintptr_t top = *AsPointer<uint32_t*>(mspace + 0x18);
    if (top < base || top >= base + size) return false;
    *begin = base;
    *end = std::min<uintptr_t>(top + 64, base + size);  // include the top chunk header
    return true;
}

auto PageDown(uintptr_t address) -> uintptr_t { return address & ~uintptr_t(kPageSize - 1); }
auto PageUp(uintptr_t address) -> uintptr_t { return PageDown(address + kPageSize - 1); }

// Tracks the pages of [begin, end) that aren't entirely inside a big block.
void TrackPages(Arena& arena, uintptr_t begin, uintptr_t end) {
    begin = PageDown(begin);
    end = PageUp(end);
    // Ask about nearby ranges in one go: a query costs more than a few hundred clean pages.
    constexpr uint32_t kMergeGap = 128 * kPageSize;
    auto add = [&](uintptr_t from, uintptr_t until) {
        for (uintptr_t page = from; page < until; page += kPageSize)
            g_store.Track(arena.region, uint32_t((page - arena.first) / kPageSize));
        // Rollbacks free the same block again and again, so most of this is covered already.
        AddRun(arena.runs, {from, uint32_t(until - from)}, kMergeGap);
    };
    uintptr_t cur = begin;
    auto big_block = arena.big.lower_bound(begin);
    if (big_block != arena.big.begin()) --big_block;
    for (; big_block != arena.big.end() && big_block->first < end; ++big_block) {
        uintptr_t inner_begin = PageUp(big_block->first), inner_end = PageDown(big_block->first + big_block->second);
        if (inner_end <= inner_begin || inner_end <= cur) continue;
        if (inner_begin > cur) add(cur, std::min(inner_begin, end));
        cur = std::max(cur, inner_end);
    }
    if (cur < end) add(cur, end);
}

// The whole pages inside a big block.
auto InnerPages(uintptr_t addr, uint32_t size) -> Range {
    uintptr_t inner_begin = PageUp(addr), inner_end = PageDown(addr + size);
    return {inner_begin, inner_end > inner_begin ? uint32_t(inner_end - inner_begin) : 0};
}
void AddPages(std::vector<uintptr_t>& pages, Range range) {
    for (uint32_t off = 0; off < range.size; off += kPageSize) pages.push_back(range.addr + off);
}

// Removes the pages inside big blocks. They can be tracked, if the memory was in other use
// before (the game frees and allocates its 8 MB textures between rounds), but their contents
// aren't saved.
void DropBigBlocks(std::vector<uintptr_t>& pages) {
    for (auto& arena : g_arenas) {
        auto next = arena.big.end();  // the first block after `last`
        uintptr_t last = ~uintptr_t(0);
        std::erase_if(pages, [&](uintptr_t page) {
            if (page < arena.first || page >= arena.tracked_end) return false;
            if (page < last) next = arena.big.upper_bound(page);
            while (next != arena.big.end() && next->first <= page) ++next;
            last = page;
            if (next == arena.big.begin()) return false;
            auto& [addr, size] = *std::prev(next);
            return page + kPageSize <= addr + size;
        });
    }
}

// The pages that may have changed since the last call with `forget`.
void FindDirty(std::vector<uintptr_t>& dirty, bool forget) {
    dirty.clear();
    for (uintptr_t page = g_data_start; page < g_data_start + g_data_size; page += kPageSize) dirty.push_back(page);
    for (auto& arena : g_arenas)
        for (auto& run : arena.runs)
            if (!arena.watched || !FindWrittenPages(run.addr, run.size, dirty, forget))
                for (uint32_t off = 0; off < run.size; off += kPageSize) dirty.push_back(run.addr + off);
}

// Starts over with the current heaps. Caller holds g_heap_lock and the heap locks.
void StartTracking(const std::vector<uintptr_t>& heaps) {
    g_store.Reset();
    g_saves.clear();
    g_arenas.clear();
    size_t data = g_store.AddRegion(g_data_start, uint32_t(PageUp(g_data_size) / kPageSize));
    for (uint32_t page = 0; page < PageUp(g_data_size) / kPageSize; ++page) g_store.Track(data, page);
    for (uintptr_t heap : heaps) {
        Arena arena;
        uintptr_t begin, end;
        arena.heap = heap;
        if (!ArenaEntry(heap, &arena.max_block)) continue;
        if (!ArenaExtent(heap, &begin, &end)) {
            Log("  arena %s: bad layout, not saved", HeapName(heap));
            continue;
        }
        uint32_t size = *AsPointer<uint32_t*>(heap + 0x38);
        arena.first = PageDown(begin);
        arena.region = g_store.AddRegion(arena.first, uint32_t((PageUp(begin + size) - arena.first) / kPageSize));
        arena.watched = IsWatched(arena.first, uint32_t(end - arena.first));
        for (auto& [addr, info] : g_blocks)
            if (info.heap == heap && info.size > arena.max_block) arena.big[addr] = info.size;
        // Forget old writes first: anything written while we copy is then found by the next save.
        std::vector<uintptr_t> old;
        if (arena.watched) FindWrittenPages(arena.first, uint32_t(PageUp(end) - arena.first), old, true);
        size_t before = g_store.PageCount();
        TrackPages(arena, begin, end);
        arena.tracked_end = PageUp(end);
        Log("  arena %-12s %#x-%#x: %zu KB saved, %zu big blocks skipped, %zu ranges, %s", HeapName(heap),
            (unsigned)begin, (unsigned)end, (g_store.PageCount() - before) * kPageSize / 1024, arena.big.size(),
            arena.runs.size(), arena.watched ? "watched for writes" : "NOT watched, comparing everything");
        g_arenas.push_back(std::move(arena));
    }
}

// Memory that came into use since the last save: past the old top, or from freed big blocks.
// What was in a big block wasn't saved, so all of it counts as changed now.
void TrackNewMemory(std::vector<uintptr_t>& dirty) {
    for (auto& arena : g_arenas) {
        uintptr_t begin, end;
        if (ArenaExtent(arena.heap, &begin, &end) && PageUp(end) > arena.tracked_end) {
            uintptr_t from = arena.tracked_end;
            arena.tracked_end = PageUp(end);
            TrackPages(arena, from, arena.tracked_end);
        }
        std::vector<Range> freed = std::move(arena.freed);
        arena.freed.clear();
        for (auto& range : freed) {
            TrackPages(arena, range.addr, range.addr + range.size);
            AddPages(dirty, InnerPages(range.addr, range.size));
        }
    }
}

auto FindDataSection() -> bool {
    auto base = GameBase();
    auto* dos = AsPointer<IMAGE_DOS_HEADER*>(base);
    auto* nt_headers = AsPointer<IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt_headers);
    for (int i = 0; i < nt_headers->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, ".data", 6) == 0) {
            g_data_start = base + sec->VirtualAddress;
            g_data_size = sec->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

auto Restored(uintptr_t address) -> bool { return g_store.Contains(address); }

auto ReadSaved(uintptr_t address, void* out, uint32_t n) -> bool { return g_store.Read(address, out, n); }
std::vector<uintptr_t> g_dirty;  // reused

// Refcounted engine objects (RObject: vtable, then a refcount at +4) referenced from memory a
// load doesn't restore: the sound manager (on WinMain's stack), its voices, the audio heap.
// Those references survive a load but the refcounts (in restored memory) go back in time,
// so objects get deleted while still in use. We count those references at save and at load
// and correct the restored refcounts by the difference.
struct RefInfo {
    uint32_t count = 0;
    uint32_t vtable = 0;
    uint32_t live_rc = 0;  // refcount when scanned
    uintptr_t from = 0;    // one place that points to it
    bool elsewhere = false;  // referenced from the audio heap, but not by a voice's state
};
using RefMap = std::unordered_map<uintptr_t, RefInfo>;

// GameApp lives on WinMain's stack, outside every heap, yet holds containers and pointers
// into the Main heap. The fields below 0xD0 belong to the engine base class (frame timing)
// and must keep running, so they are left alone.
constexpr uint32_t kAppFirst = 0xD0, kAppEnd = 0x7D4;
// Counts ticks; flashing colors and texts follow it. The engine's loop adds 1 after each
// GameApp::tick, so ticks we run ourselves must do the same.
auto TickCounter() -> uint32_t& { return *AsPointer<uint32_t*>(g_app + 0x50); }

// Since the last LogMemoryUse. `lowered` would have leaked before 0.4.8.
struct {
    uint32_t lowered = 0, ownerless = 0, unsure = 0;
} g_sound_fixes;

struct RootStats {
    size_t voices = 0, voices_outside = 0, states_outside = 0, audio_blocks = 0, words = 0;
};

// Runs on every load, so no Readable here: VirtualQuery is slow in heaps this big. The caller
// knows that the root is readable, and restored memory always is.
void ScanRoot(uintptr_t begin, uint32_t size, RefMap& out, RootStats& stats, bool elsewhere = false) {
    auto* words = AsPointer<const uint32_t*>(begin);
    for (uint32_t i = 0; i < size / 4; ++i) {
        uintptr_t value = words[i];
        ++stats.words;
        if (value < 0x10000 || (value & 3) || !Restored(value) || !Restored(value + 7)) continue;
        uint32_t ref_count = AsPointer<const uint32_t*>(value)[1];
        if (ref_count == 0 || ref_count > 100000 || !ClassNameOfVtable(*AsPointer<const uint32_t*>(value))) continue;
        RefInfo& info = out[value];
        ++info.count;
        info.vtable = *AsPointer<const uint32_t*>(value);
        info.live_rc = ref_count;
        info.from = begin + i * 4;
        info.elsewhere |= elsewhere;
    }
}

// Call with the sound lock held.
void ScanAudioRefs(RefMap& out, RootStats& stats) {
    out.clear();
    uintptr_t mgr = *AsPointer<uint32_t*>(Rva(addr::kSoundManagerPtr));
    if (!mgr) return;
    ScanRoot(mgr, addr::kSoundManagerLockOffset, out, stats);
    for (uint32_t i = 0; i < addr::kSoundVoiceCount; ++i) {
        uintptr_t voice = AsPointer<uint32_t*>(mgr + addr::kSoundVoicesOffset)[i];
        if (!voice) continue;
        ++stats.voices;
        if (!Restored(voice)) { ++stats.voices_outside; ScanRoot(voice, 0x34, out, stats); }
        uintptr_t state = *AsPointer<uint32_t*>(voice + 0x28);
        if (state && !Restored(state)) {
            ++stats.states_outside;
            ScanRoot(state, 0x38, out, stats);
        }
    }
    EnterCriticalSection(&g_heap_lock);
    std::vector<std::pair<uintptr_t, uint32_t>> blocks;
    for (auto& [user, block] : g_audio_blocks) blocks.push_back({user, std::min<uint32_t>(block.second, 0x10000)});
    LeaveCriticalSection(&g_heap_lock);
    const std::vector<uintptr_t> states = SoundStates();
    for (auto& [user, size] : blocks) {
        ++stats.audio_blocks;
        const bool state = std::any_of(states.begin(), states.end(),
                                       [&](uintptr_t address) { return address >= user && address < user + size; });
        ScanRoot(user, size, out, stats, !state);
    }
}

// Whether this sound data, or the samples object it points to (same layout as far as we
// compare), also exists in the state we are going back to.
auto SoundDataWasSaved(uintptr_t obj) -> bool {
    if (!obj || !Restored(obj) || !Restored(obj + 0x17)) return true;
    uint32_t was[6];
    bool saved = ReadSaved(obj, was, sizeof(was));
    auto* now = AsPointer<const uint32_t*>(obj);
    // vtable, a sane refcount, and the same data pointers
    return saved && was[0] == now[0] && was[1] != 0 && was[1] <= 100000 && std::memcmp(was + 3, now + 3, 12) == 0;
}

// Ends sounds whose data doesn't exist (or is different data) in the saved state. Their
// voices would otherwise keep pointers to memory that is about to become something else.
// Runs before the restore, while everything is still consistent, with the sound lock held.
void StopSoundsNewerThanSave() {
    uintptr_t mgr = *AsPointer<uint32_t*>(Rva(addr::kSoundManagerPtr));
    if (!mgr) return;
    using VoiceUpdateFn = void(__fastcall*)(void* voice, void* edx);
    auto update = AsPointer<VoiceUpdateFn>(Rva(addr::kVoiceUpdate));
    auto newer = [](uint32_t obj) {
        return !SoundDataWasSaved(obj) || (obj && Restored(obj) && Restored(obj + 0x17) && !SoundDataWasSaved(*AsPointer<uint32_t*>(obj + 0x0C)));
    };
    size_t stopped = 0, left = 0;
    for (uint32_t i = 0; i < addr::kSoundVoiceCount; ++i) {
        uint32_t voice = AsPointer<uint32_t*>(mgr + addr::kSoundVoicesOffset)[i];
        if (!voice || !Readable(voice, 0x38)) continue;
        auto* voice_words = AsPointer<uint32_t*>(voice);
        uint32_t state = voice_words[0x28 / 4];
        bool has_state = state && Readable(state, 0x38);
        auto* state_words = AsPointer<uint32_t*>(state);
        if (!newer(voice_words[1]) && !(has_state && newer(state_words[1]))) continue;
        if (!has_state) { ++left; continue; }
        state_words[0x28 / 4] = 0;  // don't queue the next loop
        state_words[0x30 / 4] = 1;  // "finished": destroy it on this update
        update(AsPointer<void*>(voice), nullptr);
        if (voice_words[0x28 / 4] || newer(voice_words[1])) ++left; else ++stopped;
    }
    if ((stopped || left) && g_verbose)
        Log("LOAD: ended %zu sounds that started after the save, %zu could not be ended", stopped, left);
}

// Compares GameApp with the save, logs what changed, and restores it.
void LoadApp(const SaveInfo& save) {
    if (!g_app || save.app.size() != kAppEnd - kAppFirst) return;
    auto* now = AsPointer<uint32_t*>(g_app + kAppFirst);
    auto* was = reinterpret_cast<const uint32_t*>(save.app.data());
    size_t changed = 0;
    for (uint32_t i = 0; i < (kAppEnd - kAppFirst) / 4; ++i) {
        if (now[i] == was[i]) continue;
        if (++changed <= 12 && g_verbose)
            Log("  GameApp+%#x: %08x -> saved %08x", kAppFirst + i * 4, now[i], was[i]);
    }
    if (changed && g_verbose) Log("LOAD: %zu GameApp fields had changed since the save", changed);
    std::memcpy(now, was, save.app.size());
    TickCounter() = save.tick_counter;
    CurrentLineWait() = save.line_wait;
}

// WinMain keeps the engine's singletons (graphics adapter, input manager, GameApp, ...) as
// locals. Offsets are relative to its ebp, which we get from GameApp's position.
constexpr int kFrameBegin = -0x3BCC, kFrameEnd = -0x14;
constexpr int kGameAppOffset = -0x1558, kHeapManagerOffset = -0x3A90;

auto WinMainEbp() -> uintptr_t {
    if (!g_app) return 0;
    uintptr_t ebp = g_app - kGameAppOffset;
    return *AsPointer<uint32_t*>(Rva(addr::kHeapManagerPtr)) == ebp + kHeapManagerOffset ? ebp : 0;
}

// Parts of the frame that must keep their live state.
auto FrameKeepLive(int off) -> bool {
    return off < -0x3A28 ||                                      // sound manager, heap manager
           (off >= -0x860 && off < -0x67C) ||                    // the heap objects, input manager
           (off >= -0x628 && off < -0x2D8) ||                    // the 16 sound voices
           (off >= -0x2E28 && off < kGameAppOffset) ||           // input devices
           (off >= kGameAppOffset && off < kGameAppOffset + int(kAppEnd));  // LoadApp does this
}

void SaveFrame(SaveInfo& save) {
    save.frame.clear();
    uintptr_t ebp = WinMainEbp();
    if (!ebp) { Log("  WinMain frame not found, not saved"); return; }
    save.frame.assign(AsPointer<uint32_t*>(ebp + kFrameBegin), AsPointer<uint32_t*>(ebp + kFrameEnd));
}

// Restores the fields that point (now or at the save) into saved memory: their live values
// may refer to objects that no longer exist. Other changed fields are only logged.
void LoadFrame(const SaveInfo& save) {
    uintptr_t ebp = WinMainEbp();
    if (!ebp || save.frame.empty()) return;
    auto* now = AsPointer<uint32_t*>(ebp + kFrameBegin);
    size_t restored = 0, other = 0;
    for (size_t i = 0; i < save.frame.size(); ++i) {
        int off = kFrameBegin + int(i * 4);
        if (now[i] == save.frame[i] || FrameKeepLive(off)) continue;
        bool pointer = Restored(now[i]) || Restored(save.frame[i]);
        if (++(pointer ? restored : other) <= 16 && g_verbose)
            Log("  WinMain ebp-%#x: %08x, saved %08x%s", -off, now[i], save.frame[i],
                pointer ? " (pointer, restored)" : " (left alone)");
        if (pointer) now[i] = save.frame[i];
    }
    if ((restored || other) && g_verbose)
        Log("LOAD: WinMain frame: %zu pointers restored, %zu other fields changed", restored, other);
}

auto SoundLockCs() -> CRITICAL_SECTION* { return AsPointer<CRITICAL_SECTION*>(SoundLock()); }

// Memory in .data that belongs to the sound system: the list of running fades (head, tail,
// count). Its nodes live in the audio heap, which a load doesn't touch, so neither may this.
auto SoundFadeList() -> Range { return {Rva(addr::kSoundFadeList), 12}; }

// Slow self-check (ini checks=1): every tracked page must equal the newest save, except where
// `holes` says otherwise. A page that doesn't was written without the system telling us, or
// just now by another thread.
void CheckAgainstStore(const char* when, std::vector<Range> holes) {
    NormalizeRanges(holes);
    size_t bad = 0;
    std::vector<uint8_t> want(kPageSize);
    g_store.ForEachPage([&](uintptr_t addr, const uint8_t* saved) {
        auto* live = AsPointer<uint8_t*>(addr);
        if (std::memcmp(live, saved, kPageSize) == 0) return;
        std::vector<uintptr_t> page{addr};
        DropBigBlocks(page);
        if (page.empty()) return;
        std::memcpy(want.data(), live, kPageSize);
        uint32_t first = kPageSize;
        for (uint32_t i = 0; i < kPageSize && first == kPageSize; i += 4) {
            uintptr_t address = addr + i;
            if (std::memcmp(&want[i], saved + i, 4) == 0) continue;
            auto hole = std::upper_bound(holes.begin(), holes.end(), address, [](uintptr_t value, const Range& range) {
                return value < range.addr + range.size;
            });
            if (hole == holes.end() || hole->addr > address) first = i;
        }
        if (first == kPageSize) return;
        if (++bad <= 8)
            Log("  CHECK %s: %#x is %08x, should be %08x", when, (unsigned)(addr + first),
                *reinterpret_cast<uint32_t*>(&want[first]), *reinterpret_cast<const uint32_t*>(saved + first));
    });
    if (bad || g_verbose) Log("CHECK %s: %zu of %zu pages differ from the save", when, bad, g_store.PageCount());
}

size_t g_start_pages = 0;
uint32_t g_save_number = 0;
double g_last_ms = 0;
LoadParts g_load_parts;

DirtyStats g_dirty_stats;

// With may_skip, false means that the network thread was busy and nothing was saved.
auto Save(size_t keep, bool may_skip = false) -> bool {
    double start = NowMs();
    NetworkTurn turn(may_skip ? 0.2 : 100);  // before any other lock
    if (turn.missed()) {
        if (may_skip) return false;
        ++g_turn_missed;
    }
    // Everything that could change memory or references while we copy.
    CRITICAL_SECTION* sound_lock = SoundLockCs();
    if (sound_lock) EnterCriticalSection(sound_lock);
    EnterCriticalSection(&g_heap_lock);
    std::vector<uintptr_t> heaps = g_heaps_seen;
    for (uintptr_t heap : heaps) EnterCriticalSection(HeapLock(heap));

    // After a change of stage much more memory may be tracked than is in use: start over.
    if (keep == 1 && g_store.PageCount() > g_start_pages + g_start_pages / 10) g_saves.clear();
    bool fresh = g_saves.empty();
    ++g_save_number;
    // Before we look at memory, because it may change some.
    size_t kept = std::min(keep - 1, g_saves.size());  // older saves that stay
    GraphicsBeforeSave(g_save_number, kept ? g_saves[g_saves.size() - kept].number : g_save_number);
    std::vector<uintptr_t>& dirty = g_dirty;
    if (fresh) {
        StartTracking(heaps);
        g_start_pages = g_store.PageCount();
        dirty.clear();
    } else {
        double ask = NowMs();
        FindDirty(dirty, true);
        g_dirty_stats = {NowMs() - ask, dirty.size(), 0};
        TrackNewMemory(dirty);
        DropBigBlocks(dirty);
    }
    double found = NowMs();
    size_t changed = g_store.Save(dirty);
    g_dirty_stats.changed = changed;
    g_saves.emplace_back();
    SaveInfo& save = g_saves.back();
    save.tick = g_tick;
    save.seq = g_seq;
    save.number = g_save_number;
    save.app.assign(AsPointer<uint8_t*>(g_app + kAppFirst), AsPointer<uint8_t*>(g_app + kAppEnd));
    save.tick_counter = TickCounter();
    save.line_wait = CurrentLineWait();
    SaveFrame(save);
    save.sounds = PlayingSounds();
    save.sound_refs = SoundRefs();
    SoundsAfterSave(save.number);
    g_store.Trim(keep);
    while (g_saves.size() > keep) g_saves.pop_front();
    double took = g_last_ms = NowMs() - start;
    if (g_checks && g_verbose) CheckAgainstStore("after save", {});

    for (auto heap = heaps.rbegin(); heap != heaps.rend(); ++heap) LeaveCriticalSection(HeapLock(*heap));
    LeaveCriticalSection(&g_heap_lock);
    if (sound_lock) LeaveCriticalSection(sound_lock);
    size_t ranges = 0;
    for (auto& arena : g_arenas) ranges += arena.runs.size();
    if (g_verbose)
        Log("SAVE at tick %u took %.2f ms (%.2f to find the changes): %zu of %zu pages changed, %zu ranges%s", g_tick, took,
            found - start, changed, g_store.PageCount(), ranges, fresh ? " (first save, copied everything)" : "");
    return true;
}

// Goes back to the save `back` saves ago (0 = newest).
auto Load(size_t back) -> bool {
    if (back >= g_saves.size()) {
        Log("LOAD: there is no such save (%zu saves, asked for %zu back)", g_saves.size(), back);
        return false;
    }
    const size_t target = g_saves.size() - 1 - back;
    double start = NowMs();
    NetworkTurn turn;  // before any other lock
    g_turn_missed += turn.missed();
    CRITICAL_SECTION* sound_lock = SoundLockCs();
    if (sound_lock) EnterCriticalSection(sound_lock);  // voices can't change refs during the load
    g_store.Rewind(back);  // from here on, ReadSaved gives the state we are going back to
    RefMap live_refs;
    RootStats live_stats;
    std::vector<uintptr_t> sound_refs;
    if (sound_lock) {
        SoundsBeforeLoad(g_saves[target].number, &SoundDataWasSaved);
        StopSoundsNewerThanSave();
        ScanAudioRefs(live_refs, live_stats);
        sound_refs = SoundRefs();
        std::erase_if(sound_refs, [](uintptr_t sound) { return !SoundDataWasSaved(sound); });
    }

    // Hold the locks that guard what we are about to replace: every engine heap, and the
    // refcounts (0xA1DEF0) and sound data counters (0xA1F040) that the audio thread touches.
    EnterCriticalSection(&g_heap_lock);
    std::vector<uintptr_t> heaps = g_heaps_seen;
    for (uintptr_t heap : heaps) EnterCriticalSection(HeapLock(heap));
    auto* ref_lock = AsPointer<CRITICAL_SECTION*>(Rva(addr::kRefCountLock));
    auto* sound_data_lock = AsPointer<CRITICAL_SECTION*>(Rva(addr::kSoundDataLock));
    EnterCriticalSection(sound_data_lock);
    EnterCriticalSection(ref_lock);
    double prepared = NowMs();

    std::vector<Range> holes{SoundFadeList()};
    for (auto& kept : g_kept) {  // before the block table goes back
        auto entry = g_blocks.find(kept.what.block);
        if (!kept.seq || (entry != g_blocks.end() && entry->second.seq == kept.seq))
            holes.insert(holes.end(), kept.what.parts.begin(), kept.what.parts.end());
    }

    // They still count as written after this. We are about to write to most of them, and that is much
    // faster if the system doesn't have to notice it again. The next save looks at them either way.
    FindDirty(g_dirty, false);
    g_dirty_stats = {NowMs() - prepared, g_dirty.size(), 0};
    // Big blocks that are there now, or went away since the last save: no save knows what was
    // written into them. If that memory was something else in the save we go back to, all of it
    // has to go back.
    for (auto& arena : g_arenas) {
        for (auto& range : arena.freed) AddPages(g_dirty, InnerPages(range.addr, range.size));
        for (size_t i = g_saves.size(); i-- > target;)
            for (auto& [addr, was] : g_saves[i].blocks_before)
                if (auto big = arena.big.find(addr); big != arena.big.end())
                    AddPages(g_dirty, InnerPages(addr, big->second));
    }

    // Our block table must match the restored allocators.
    std::vector<Range> big_again;
    for (size_t i = g_saves.size(); i-- > target;) {
        for (auto& [addr, was] : g_saves[i].blocks_before) {
            auto entry = g_blocks.find(addr);
            for (auto& arena : g_arenas) {
                if (was.size != kNoBlock ? was.heap != arena.heap
                                         : (entry == g_blocks.end() || entry->second.heap != arena.heap))
                    continue;
                if (arena.big.erase(addr))
                    arena.freed.push_back({addr, entry == g_blocks.end() ? 0 : entry->second.size});
                if (was.size != kNoBlock && was.size > arena.max_block) {
                    arena.big[addr] = was.size;
                    big_again.push_back(InnerPages(addr, was.size));
                }
            }
            if (was.size == kNoBlock) { if (entry != g_blocks.end()) g_blocks.erase(entry); }
            else g_blocks[addr] = was;
        }
        g_saves[i].blocks_before.clear();
    }
    DropBigBlocks(g_dirty);
    g_store.AddDirty(g_dirty);
    for (auto& range : big_again) g_store.Skip(range.addr, range.addr + range.size);  // Rewind may have added these
    double found = NowMs();

    // Locks are never written: another thread can start waiting on one at any moment, and
    // overwriting it, even with a copy taken a moment ago, loses that waiter and breaks the
    // lock. A lock is skipped only if both the live and the saved bytes are a lock (in .data,
    // only the live ones): anything else at that address is ordinary data and must go back.
    int locks_checked = 0;
    for (uint32_t i = 0; i < kCsSlots; ++i) {
        uintptr_t section = uint32_t(g_cs_table[i]);
        if (section < 0x10000 || !(g_store.Pending(section) || g_store.Pending(section + sizeof(CRITICAL_SECTION) - 1)))
            continue;
        ++locks_checked;
        bool in_data = section >= g_data_start && section < g_data_start + g_data_size;
        auto* now = AsPointer<const CRITICAL_SECTION*>(section);
        CRITICAL_SECTION was;
        if (!ReadSaved(section, &was, sizeof(was))) continue;
        if (LooksLikeLock(*now, section) &&
            (in_data || (was.DebugInfo == now->DebugInfo && LooksLikeLock(was, section))))
            holes.push_back({section, sizeof(CRITICAL_SECTION)});
    }
    NormalizeRanges(holes);
    double locks_done = NowMs();

    LoadApp(g_saves[target]);
    GraphicsUndoAfter(g_saves[target].number);
    LoadFrame(g_saves[target]);
    double apply_start = NowMs();
    size_t written = g_store.Apply(holes);
    double applied = NowMs();
    const std::vector<uintptr_t> saved_sound_refs = g_saves[target].sound_refs;
    for (uintptr_t obj : FixPlayCounts(g_saves[target].sounds, &Restored))
        if (g_checks) holes.push_back({obj + 0x3C, 8});

    g_saves.resize(target + 1);

    // Sounds that voices had references to at the save, or have now: their counts can be made exact.
    std::vector<uintptr_t> ownerless;
    std::unordered_set<uintptr_t> exact;
    std::vector<uintptr_t> sounds = saved_sound_refs;
    sounds.insert(sounds.end(), sound_refs.begin(), sound_refs.end());
    std::sort(sounds.begin(), sounds.end());
    sounds.erase(std::unique(sounds.begin(), sounds.end()), sounds.end());
    for (uintptr_t sound : sounds) {
        if (!Restored(sound) || !Restored(sound + 0x47) || *AsPointer<uint32_t*>(sound) != Rva(addr::kSoundDataVtable))
            continue;
        if (auto entry = live_refs.find(sound); entry != live_refs.end() && entry->second.elsewhere) {
            ++g_sound_fixes.unsure;
            continue;
        }
        uint32_t& count = AsPointer<uint32_t*>(sound)[1];
        const std::optional<uint32_t> right = RefsAfterLoad(count, sound, saved_sound_refs, sound_refs);
        if (!right) {
            ++g_sound_fixes.unsure;
            continue;
        }
        exact.insert(sound);
        // What the rule below would have made of it.
        const auto live = live_refs.find(sound);
        if (std::max(count, live == live_refs.end() ? 0 : live->second.live_rc) > *right) ++g_sound_fixes.lowered;
        if (count == *right) continue;
        count = std::max(*right, 1u);
        if (!*right) ownerless.push_back(sound);
        if (g_checks) holes.push_back({sound + 4, 4});
    }

    // For everything else the sound system refers to we can't tell. Never let a load lower the refcount of
    // an object that exists both now and in the restored state: the sound system still holds references. A
    // too-high count only leaks; a too-low one deletes something that is still in use.
    size_t raised = 0, orphans = 0;
    for (auto& [obj, info] : live_refs) {
        if (exact.contains(obj)) continue;
        auto* object = AsPointer<int32_t*>(obj);
        if (uint32_t(object[0]) != info.vtable || object[1] <= 0) {
            if (++orphans <= 8 && g_verbose)
                Log("  sound ref orphan %#x: refcount was %d, referenced from %#x", (unsigned)obj, int(info.live_rc),
                    (unsigned)info.from);
            continue;
        }
        if (g_checks) holes.push_back({obj + 4, 4});
        if (object[1] >= int32_t(info.live_rc)) continue;
        object[1] = int32_t(info.live_rc);
        ++raised;
    }
    double check_start = NowMs();
    g_load_parts = {prepared - start, found - prepared, check_start - found, 0, locks_done - found, locks_checked, applied - apply_start,
                    check_start - applied};
    if (g_checks && g_verbose) CheckAgainstStore("after load", holes);
    double check_ms = NowMs() - check_start;
    // After the check, because it changes some of the restored memory.
    GraphicsAfterLoad([](uintptr_t address, uint32_t n) { return g_store.Changed(address, n); });
    for (uintptr_t sound : ownerless) ReleaseSound(sound, 1);
    g_sound_fixes.ownerless += uint32_t(ownerless.size());
    double took = g_last_ms = NowMs() - start - check_ms;
    g_load_parts.graphics = NowMs() - check_start - check_ms;
    LeaveCriticalSection(ref_lock);
    LeaveCriticalSection(sound_data_lock);
    for (auto heap = heaps.rbegin(); heap != heaps.rend(); ++heap) LeaveCriticalSection(HeapLock(*heap));
    LeaveCriticalSection(&g_heap_lock);
    if (sound_lock) LeaveCriticalSection(sound_lock);

    const SaveInfo& save = g_saves.back();
    if (g_verbose)
        Log("LOAD tick %u -> %u took %.2f ms (%.2f for sounds and locks): %zu pages written, %zu locks and sound "
            "lists left alone, %zu sound refcounts raised, %zu orphans", g_tick, save.tick, took, prepared - start,
            written, holes.size(), raised, orphans);
    if (g_verbose) LogGraphics();
    if (g_verbose) LogSounds();
    g_last_load_tick = g_tick;
    g_trace_seq = save.seq;
    g_trace_until_tick = g_tick + 180;
    return true;
}

void LogMemory() {
    EnterCriticalSection(&g_heap_lock);
    std::map<uintptr_t, std::pair<size_t, size_t>> heaps;  // blocks, bytes
    for (auto& [addr, info] : g_blocks) {
        auto& total = heaps[info.heap];
        ++total.first;
        total.second += info.size;
    }
    std::string text;
    for (auto& [heap, total] : heaps) {
        char part[80];
        std::snprintf(part, sizeof(part), "%s %.1f MB in %zu blocks, ", HeapName(heap), double(total.second) / (1024 * 1024),
                      total.first);
        text += part;
    }
    const size_t audio = g_audio_live_bytes;
    LeaveCriticalSection(&g_heap_lock);
    Log("memory in use: %ssounds playing %.1f MB; %u sound data objects", text.c_str(), double(audio) / (1024 * 1024),
        *AsPointer<const uint32_t*>(Rva(addr::kSoundDataInUse)));
    Log("  sound references after loads: %u counts would have leaked and were made right, %u of those sounds had no owner "
        "left and were deleted, %u left as they were", g_sound_fixes.lowered, g_sound_fixes.ownerless, g_sound_fixes.unsure);
    g_sound_fixes = {};
}

#if BSR_TESTS
void LogStats() {
    EnterCriticalSection(&g_heap_lock);
    std::unordered_map<uint64_t, std::pair<size_t, size_t>> groups;
    for (auto& [addr, info] : g_blocks) {
        auto& total = groups[(uint64_t(info.thread) << 32) | uint32_t(info.heap)];
        ++total.first;
        total.second += info.size;
    }
    LeaveCriticalSection(&g_heap_lock);
    Log("heap stats (game thread %lu): audio heap %zu blocks live, %zu KB, %u allocations so far",
        g_game_thread, g_audio_blocks.size(), g_audio_live_bytes / 1024, g_audio_allocs);
    for (auto& [key, total] : groups)
        Log("  thread %lu heap %-16s: %zu blocks, %zu KB", (unsigned long)(key >> 32),
            HeapName(uintptr_t(key & 0xffffffff)), total.first, total.second / 1024);
}
#endif

// ---------------------------------------------------------------------------
// Tick hook: the only place we touch game state
// ---------------------------------------------------------------------------

using AbortFn = void(__cdecl*)();
AbortFn g_orig_abort = nullptr;
void __cdecl AbortHook() {
    char buf[200];
    GameStack(__builtin_frame_address(0), buf, sizeof(buf));
    Log("ABORT called by the game (thread %lu, tick %u) |%s", GetCurrentThreadId(), g_tick, buf);
    g_orig_abort();
}

using TickFn = void(__fastcall*)(void* self, void* edx);
TickFn g_orig_tick = nullptr;

#if BSR_TESTS
// Hotkeys are read from two independent sources, because GetAsyncKeyState alone stopped
// reporting presses mid-session under Proton: GetAsyncKeyState, and the keyboard state the
// game itself fetches. Each source has its own edge detection, so one getting stuck
// doesn't block the other.
decltype(&GetKeyboardState) g_real_get_keyboard_state = nullptr;
volatile uint8_t g_game_keys[256];
volatile LONG g_game_key_polls = 0;

auto WINAPI HookGetKeyboardState(PBYTE keys) -> BOOL {
    BOOL success = g_real_get_keyboard_state(keys);
    if (success && keys) {
        for (int key_code : {VK_F4, VK_F5, VK_F6, VK_F7, VK_F8}) g_game_keys[key_code] = keys[key_code];
        InterlockedIncrement(&g_game_key_polls);
    }
    return success;
}

struct Hotkey {
    int vk;
    const char* name;
    bool async_down = false, game_down = false;
    DWORD last = 0;
    uint32_t presses = 0;
};
Hotkey g_hotkeys[] = {{VK_F5, "F5"}, {VK_F6, "F6"}, {VK_F8, "F8"}, {VK_F7, "F7"}, {VK_F4, "F4"}, {VK_F3, "F3"}};

auto KeyPressed(Hotkey& hotkey) -> bool {
    bool async_now = (GetAsyncKeyState(hotkey.vk) & 0x8000) != 0;
    bool game_now = (g_game_keys[hotkey.vk] & 0x80) != 0;
    bool async_edge = async_now && !hotkey.async_down;
    bool game_edge = game_now && !hotkey.game_down;
    hotkey.async_down = async_now;
    hotkey.game_down = game_now;
    if (!async_edge && !game_edge) return false;
    DWORD now = GetTickCount();
    if (hotkey.presses && now - hotkey.last < 150) return false;  // same press, seen by both sources
    hotkey.last = now;
    ++hotkey.presses;
    Log("hotkey %s (async %d, game keyboard %d)", hotkey.name, async_edge, game_edge);
    return true;
}

// Every 5 seconds: enough to tell a missed key press from a save/load that failed.
void LogHotkeyStatus() {
    static DWORD last = 0;
    DWORD now = GetTickCount();
    if (now - last < 5000) return;
    last = now;
    DWORD pid = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &pid);
    Log("hotkeys: tick %u, game window focused %d, game keyboard polls %ld | F5 async %d game %d "
        "presses %u | F6 async %d game %d presses %u", g_tick, pid == GetCurrentProcessId(),
        g_game_key_polls, g_hotkeys[0].async_down, g_hotkeys[0].game_down, g_hotkeys[0].presses,
        g_hotkeys[1].async_down, g_hotkeys[1].game_down, g_hotkeys[1].presses);
    LogVoiceSlots();
}

// The test keys. Not while a test or an online session runs.
void HandleHotkeys() {
    LogHotkeyStatus();
    bool f5_pressed = KeyPressed(g_hotkeys[0]), f6_pressed = KeyPressed(g_hotkeys[1]);
    bool f8_pressed = KeyPressed(g_hotkeys[2]), f7_pressed = KeyPressed(g_hotkeys[3]),
         f4_pressed = KeyPressed(g_hotkeys[4]);
    bool f3_pressed = KeyPressed(g_hotkeys[5]);
    if (!SyncTestRunning() && !StressRunning() && !NetplayRunning() && !OnlineSession()) {
        if (f5_pressed) Save(1);
        if (f6_pressed) Load(0);
        if (f7_pressed) SyncTestStart();
        if (f4_pressed) StressStart();
        if (f3_pressed) NetplayStressStart();
    }
    if (f8_pressed) LogStats();
}
#endif

void __fastcall TickHook(void* self, void* edx) {
    if (!g_game_thread) {
        // First tick: the game is fully started (imports resolved, CRT up), so this is
        // a safe moment to start tracking allocations.
        g_game_thread = GetCurrentThreadId();
        bool hooked = PatchIat(addr::kIatHeapAlloc, &HookAlloc, &g_real_alloc) &&
                  PatchIat(addr::kIatHeapFree, &HookFree, &g_real_free) &&
                  PatchIat(addr::kIatHeapReAlloc, &HookReAlloc, &g_real_realloc);
        Log("game thread is %lu; heap tracking %s", g_game_thread, hooked ? "on" : "FAILED");
#if BSR_TESTS
        if (!PatchIat(addr::kIatGetKeyboardState, &HookGetKeyboardState, &g_real_get_keyboard_state))
            Log("state: could not hook GetKeyboardState");
        Log("F5 = save, F6 = load, F7 = determinism test, F4 = rollback stress test, F3 = GekkoNet stress test, F8 = heap stats");
#endif
    }
    g_app = reinterpret_cast<uintptr_t>(self);
#if BSR_TESTS
    HandleHotkeys();
    const bool testing = StressRunning() || NetplayRunning();
#else
    constexpr bool testing = false;
#endif
    const bool online = OnlineRoundRunning();
    FixedLineWait(testing || online);
    if (online) {
        OnlineRoundTick([&] {
            g_orig_tick(self, edx);
            // A tick that waits for the other player doesn't count: the end of a round measures
            // time with this counter, and it has to come out the same for both.
            if (!OnlineRoundRunning() || OnlineRoundMayTick()) ++TickCounter();
        });
        --TickCounter();
#if BSR_TESTS
    } else if (testing) {
        auto tick = [&] {
            g_orig_tick(self, edx);
            ++TickCounter();
        };
        StressRunning() ? StressTick(tick) : NetplayTick(tick);
        --TickCounter();  // the engine's loop is about to add this one
    } else {
        SyncTestBeforeTick();
        g_orig_tick(self, edx);
        SyncTestAfterTick();
#else
    } else {
        g_orig_tick(self, edx);
#endif
    }
    SoundsAfterRealTick();
    ++g_tick;
    DrawingStartsNow();
}

}  // namespace

auto NowMs() -> double {
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    return double(counter.QuadPart) * 1000.0 / double(frequency.QuadPart);
}

void SaveState(size_t keep) { Save(keep); }
auto TrySaveState(size_t keep) -> bool { return Save(keep, true); }
auto LastNetworkWaitMs() -> double { return g_turn_last; }
auto InSavedMemory(uintptr_t addr) -> bool { return Restored(addr); }
auto LoadState(size_t back) -> bool { return Load(back); }
void SetVerbose(bool enabled) { g_verbose = enabled; }
auto LastSaveLoadMs() -> double { return g_last_ms; }
auto LastDirtyStats() -> DirtyStats { return g_dirty_stats; }
void LogMemoryUse() { LogMemory(); }
auto LastLoadParts() -> LoadParts { return g_load_parts; }

void ForgetSaves() {
    EnterCriticalSection(&g_heap_lock);
    g_saves.clear();  // the next save starts over
    LeaveCriticalSection(&g_heap_lock);
}

void AllocateOutsideSaves(bool enabled) { g_allocate_outside = enabled; }

void KeepBlocksLive(const std::vector<KeptBlock>& blocks) {
    EnterCriticalSection(&g_heap_lock);
    g_kept.clear();
    if (!blocks.empty()) {
        g_other_threads.clear();
        g_other_thread_calls = 0;
        g_turn_longest = 0;
        g_turn_missed = 0;
    }
    for (auto& block : blocks)
        if (auto entry = g_blocks.find(block.block); entry != g_blocks.end())
            g_kept.push_back({block, entry->second.seq});
        else g_kept.push_back({block, 0});  // made before we looked: never freed, as far as we know
    InterlockedExchange(&g_keeping, !g_kept.empty());
    std::vector<LateFree> frees;
    if (!g_keeping) frees.swap(g_late_frees);
    LeaveCriticalSection(&g_heap_lock);
    for (const LateFree& late : frees) {
        uint32_t seq = 0;
        BlockSize(late.p, &seq);
        if (seq == late.seq) late.free(late.heap, nullptr, late.p);  // otherwise a load took the block back
    }
}

void LogOtherThreads() {
    EnterCriticalSection(&g_heap_lock);
    size_t gone = 0;
    for (auto& kept : g_kept) {
        auto entry = g_blocks.find(kept.what.block);
        gone += kept.seq && (entry == g_blocks.end() || entry->second.seq != kept.seq);
    }
    Log("round:   %zu blocks left alone, %zu of them freed since; other threads used engine memory %u times", g_kept.size(),
        gone, g_other_thread_calls);
    Log("round:   waited up to %.2f ms for the network thread, gave up %u times; %zu frees postponed", g_turn_longest,
        g_turn_missed, g_late_frees.size());
    int lines = 0;
    for (auto& [what, count] : g_other_threads)
        if (++lines <= 12) Log("round:     %u x %s", count, what.c_str());
    LeaveCriticalSection(&g_heap_lock);
}

void ForEachSavedObject(const std::function<void(uintptr_t, const char*)>& visit) {
    std::unordered_map<uint32_t, const char*> classes;  // vtable -> name or nullptr
    uint32_t rdata_begin = GameBase() + 0x44E000, rdata_end = uint32_t(g_data_start);  // .rdata
    for (auto& arena : g_arenas) {
        if (std::strcmp(HeapName(arena.heap), "Main") != 0) continue;
        g_store.ForEachPage([&](uintptr_t addr, const uint8_t* saved) {
            if (addr < arena.first || addr >= arena.tracked_end) return;
            auto* words = reinterpret_cast<const uint32_t*>(saved);
            for (uint32_t i = 0; i < kPageSize / 4; ++i) {
                if (words[i] < rdata_begin || words[i] >= rdata_end || (words[i] & 3)) continue;
                auto [entry, fresh] = classes.try_emplace(words[i], nullptr);
                if (fresh) entry->second = ClassNameOf(reinterpret_cast<uintptr_t>(&words[i]));
                if (entry->second) visit(addr + i * 4, entry->second);
            }
        });
    }
}

void ForEachMainBlock(const std::function<void(uintptr_t, uint32_t)>& visit) {
    EnterCriticalSection(&g_heap_lock);
    for (auto& [addr, info] : g_blocks)
        if (info.heap && info.size <= 256 * 1024 && std::strcmp(HeapName(info.heap), "Main") == 0)
            visit(addr, info.size);
    LeaveCriticalSection(&g_heap_lock);
}

void LogDiffFromSave(const char* label, uint32_t addr) {
    if (g_saves.empty() || addr < 0x10000) return;
    constexpr uint32_t kBefore = 0x10, kSize = 0xA0;
    addr &= ~3u;
    uint32_t was[kSize / 4];
    if (!ReadSaved(addr - kBefore, was, kSize) || !Readable(addr - kBefore, kSize)) return;
    auto* now = AsPointer<const uint32_t*>(addr - kBefore);
    Log("  memory at %s=%#x vs save (last load %u ticks ago), first words now %08x %08x %08x %08x, "
        "saved %08x %08x %08x %08x", label, addr, g_tick - g_last_load_tick, now[4], now[5], now[6],
        now[7], was[4], was[5], was[6], was[7]);
    int shown = 0;
    for (uint32_t i = 0; i < kSize / 4 && shown < 12; ++i)
        if (now[i] != was[i]) {
            Log("    %+d: %08x, saved %08x", int(i * 4) - int(kBefore), now[i], was[i]);
            ++shown;
        }
    if (!shown) Log("    identical to the save");
}

auto StateInit(const wchar_t* ini) -> bool {
    InitializeCriticalSection(&g_heap_lock);
    InitializeCriticalSection(&g_network_turn);
    wchar_t buf[512];
    GetPrivateProfileStringW(L"state", L"arena_heaps", L"Main:1048576,Device Heap:256", buf, 512, ini);
    WideCharToMultiByte(CP_UTF8, 0, buf, -1, g_arena_heaps, sizeof(g_arena_heaps), nullptr, nullptr);
#if BSR_TESTS
    g_checks = GetPrivateProfileIntW(L"state", L"checks", 0, ini) != 0;
#endif
    Log("state: saving whole arenas for heaps [%s]", g_arena_heaps);
    LogWatchedMemory();
    if (!FindDataSection()) {
        Log("state: .data section not found");
        return false;
    }
    Log("state: .data at %#x (%u KB)", (unsigned)g_data_start, g_data_size / 1024);

    {
        // Check our idea of what a lock looks like against this Windows/Wine version.
        g_lock_style = ThisLockStyle();
        CRITICAL_SECTION test;
        InitializeCriticalSection(&test);
        auto check = [&] { return LooksLikeLock(test, reinterpret_cast<uintptr_t>(&test)); };
        bool idle = check();
        EnterCriticalSection(&test);
        const LockFields fields = FieldsOf(test);
        bool held = check();
        LeaveCriticalSection(&test);
        bool free = check();
        Log("state: lock check: idle %d, held %d, free again %d (all should be 1); held is count %d, repeats %d, "
            "thread %u, debug %#x", idle, held, free, int(fields.count), int(fields.recursion), unsigned(fields.owner), unsigned(fields.debug));
        DeleteCriticalSection(&test);
        if (!idle || !held || !free) return false;
    }
    g_tls_audio = TlsAlloc();
    if (!PatchIat(addr::kIatEnterCriticalSection, &HookEnter, &g_real_enter) ||
        !PatchIat(addr::kIatLeaveCriticalSection, &HookLeave, &g_real_leave) ||
        !PatchIat(addr::kIatDeleteCriticalSection, &HookDeleteCs, &g_real_delete_cs)) {
        Log("state: could not hook the critical section imports");
        return false;
    }
    Log("state: audio allocations (inside the sound manager lock) go to a separate heap");

    bool hooked = Hook(addr::kFixedHeapAlloc, &FixedAlloc, &g_fixed_alloc, "RFixedSizeHeap::alloc") &&
              Hook(addr::kFixedHeapFree, &FixedFree, &g_fixed_free, "RFixedSizeHeap::free") &&
              Hook(addr::kFixedHeapRealloc, &FixedRealloc, &g_fixed_realloc, "RFixedSizeHeap::realloc") &&
              Hook(addr::kFreeHeapAlloc, &FreeSizeAlloc, &g_free_alloc, "RFreeSizeHeap::alloc") &&
              Hook(addr::kFreeHeapFree, &FreeSizeFree, &g_free_free, "RFreeSizeHeap::free") &&
              Hook(addr::kNetWorkerStep, &NetworkStepHook, &g_network_step, "network thread") &&
              Hook(addr::kAppTick, &TickHook, &g_orig_tick, "GameApp::tick") &&
              Hook(addr::kCrtAbort, &AbortHook, &g_orig_abort, "abort");
    if (!hooked) return false;
    if (!InputsInit()) return false;
    const bool online = OnlineInit();
    if (!LineWaitInit(&TickCounter)) Log("state: the end of a round will not wait the same time in every replay");
    if (!SoundsInit(&TickCounter)) Log("state: sounds will restart after every load");
    if (!GraphicsInit()) Log("state: graphics may look wrong right after a load");
#if BSR_TESTS
    if (!RngTraceInit() || !WatchInit()) Log("state: the determinism test will report less detail");
#endif
    Log("state: tick hooked, heap tracking starts at the first tick");
    return online;
}

}  // namespace bsr

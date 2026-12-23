#include "state.h"

#include <windows.h>

#include <MinHook.h>

#include <cstdint>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <deque>
#include <map>
#include <string>
#include <unordered_map>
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
#include "rtti.h"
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
inline bool IsCrtHeap(HANDLE h) { return h == *reinterpret_cast<HANDLE*>(Rva(addr::kCrtHeapHandle)); }

decltype(&HeapAlloc) g_real_alloc = nullptr;
decltype(&HeapFree) g_real_free = nullptr;
decltype(&HeapReAlloc) g_real_realloc = nullptr;

bool InAudio();
void AudioForgetRaw(uintptr_t raw);
LPVOID WINAPI HookAlloc(HANDLE heap, DWORD flags, SIZE_T size) {
    LPVOID p = g_real_alloc(heap, flags, size);
    if (p && IsCrtHeap(heap) && !InAudio()) {
        EnterCriticalSection(&g_heap_lock);
        g_blocks[reinterpret_cast<uintptr_t>(p)] = {static_cast<uint32_t>(size),
                                                    GetCurrentThreadId(), ++g_seq, 0};
        LeaveCriticalSection(&g_heap_lock);
    }
    return p;
}

BOOL WINAPI HookFree(HANDLE heap, DWORD flags, LPVOID p) {
    if (p && IsCrtHeap(heap)) {
        EnterCriticalSection(&g_heap_lock);
        g_blocks.erase(reinterpret_cast<uintptr_t>(p));
        AudioForgetRaw(reinterpret_cast<uintptr_t>(p));
        LeaveCriticalSection(&g_heap_lock);
    }
    return g_real_free(heap, flags, p);
}

LPVOID WINAPI HookReAlloc(HANDLE heap, DWORD flags, LPVOID p, SIZE_T size) {
    LPVOID q = g_real_realloc(heap, flags, p, size);
    if (q && IsCrtHeap(heap)) {
        EnterCriticalSection(&g_heap_lock);
        g_blocks.erase(reinterpret_cast<uintptr_t>(p));
        g_blocks[reinterpret_cast<uintptr_t>(q)] = {static_cast<uint32_t>(size),
                                                    GetCurrentThreadId(), ++g_seq, 0};
        LeaveCriticalSection(&g_heap_lock);
    }
    return q;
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

uintptr_t SoundLock() {
    uintptr_t mgr = *reinterpret_cast<uint32_t*>(Rva(addr::kSoundManagerPtr));
    return mgr ? mgr + addr::kSoundManagerLockOffset : 0;
}

// Every critical section the game has entered. Locks must keep their live state across a
// load: restoring an old LockCount/OwningThread corrupts them for the other threads.
constexpr uint32_t kCsSlots = 8192;
volatile LONG g_cs_table[kCsSlots];
constexpr LONG kCsDeleted = 1;  // slot of a deleted lock: reusable, but lookups go past it
volatile LONG* CsSlot(uintptr_t cs, uint32_t i) {
    uint32_t h = (uint32_t(cs) * 2654435761u) >> 19;  // 13 bits
    return &g_cs_table[(h + i) & (kCsSlots - 1)];
}
void RecordCs(uintptr_t cs) {
    volatile LONG* reusable = nullptr;
    for (uint32_t i = 0; i < 64; ++i) {
        volatile LONG* slot = CsSlot(cs, i);
        LONG v = *slot;
        if (v == LONG(cs)) return;
        if (v == kCsDeleted && !reusable) reusable = slot;
        if (v != 0) continue;
        if (reusable && InterlockedCompareExchange(reusable, LONG(cs), kCsDeleted) == kCsDeleted) return;
        if (InterlockedCompareExchange(slot, LONG(cs), 0) == 0 || *slot == LONG(cs)) return;
    }
    if (reusable) InterlockedCompareExchange(reusable, LONG(cs), kCsDeleted);
}

decltype(&DeleteCriticalSection) g_real_delete_cs = nullptr;
void WINAPI HookDeleteCs(LPCRITICAL_SECTION cs) {
    for (uint32_t i = 0; i < 64; ++i) {
        volatile LONG* slot = CsSlot(reinterpret_cast<uintptr_t>(cs), i);
        if (*slot == 0) break;
        InterlockedCompareExchange(slot, kCsDeleted, reinterpret_cast<LONG>(cs));
    }
    g_real_delete_cs(cs);
}

// Whether these bytes are really a lock that lives at `addr`. The table alone isn't proof:
// an object can be freed without deleting its lock, and its memory then holds other data.
LockStyle g_lock_style = LockStyle::kCountsUp;
bool LooksLikeLock(const CRITICAL_SECTION& c, uintptr_t addr) {
    uintptr_t dbg = reinterpret_cast<uintptr_t>(c.DebugInfo);
    bool has_debug = dbg != 0 && dbg != uintptr_t(-1);
    if (has_debug && (!Readable(dbg, 8) || reinterpret_cast<const uint32_t*>(dbg)[1] != addr)) return false;
    return IsLock(FieldsOf(c), g_lock_style);
}

void WINAPI HookEnter(LPCRITICAL_SECTION cs) {
    RecordCs(reinterpret_cast<uintptr_t>(cs));
    g_real_enter(cs);
    if (reinterpret_cast<uintptr_t>(cs) == SoundLock()) {
        uintptr_t d = reinterpret_cast<uintptr_t>(TlsGetValue(g_tls_audio));
        TlsSetValue(g_tls_audio, reinterpret_cast<void*>(d + 1));
    }
}

void WINAPI HookLeave(LPCRITICAL_SECTION cs) {
    if (reinterpret_cast<uintptr_t>(cs) == SoundLock()) {
        uintptr_t d = reinterpret_cast<uintptr_t>(TlsGetValue(g_tls_audio));
        if (d) TlsSetValue(g_tls_audio, reinterpret_cast<void*>(d - 1));
    }
    g_real_leave(cs);
}

bool InAudio() {
    return g_tls_audio != TLS_OUT_OF_INDEXES && TlsGetValue(g_tls_audio) != nullptr;
}

// Audio blocks come from the game's own CRT malloc, laid out exactly like the engine's
// fallback path in its global new (0x69CAF0): user = (raw + 7) & ~3, raw stored at
// user[-1]. The engine's global delete (0x69CB50) sees a pointer outside every heap and
// frees it with free(user[-1]), so it handles these blocks correctly on its own.
using CrtMallocFn = void*(__cdecl*)(size_t);
using CrtFreeFn = void(__cdecl*)(void*);

void* AudioAlloc(uint32_t size, uint32_t align) {
    auto crt_malloc = reinterpret_cast<CrtMallocFn>(Rva(addr::kCrtMalloc));
    if (align > 4) size += align;  // the engine only asks for 4 in practice; stay safe
    uintptr_t raw = reinterpret_cast<uintptr_t>(crt_malloc(size + 8));
    if (!raw) return nullptr;
    uintptr_t user = (raw + 7) & ~uintptr_t(3);
    if (align > 4) user = (user + align - 1) & ~uintptr_t(align - 1);
    reinterpret_cast<uint32_t*>(user)[-1] = static_cast<uint32_t>(raw);
    std::memset(reinterpret_cast<void*>(user), 0, size);
    EnterCriticalSection(&g_heap_lock);
    g_audio_blocks[user] = {raw, size};
    g_audio_live_bytes += size;
    ++g_audio_allocs;
    LeaveCriticalSection(&g_heap_lock);
    return reinterpret_cast<void*>(user);
}

// Frees p if it came from the audio heap. Returns false if it didn't.
bool AudioFree(void* p) {
    EnterCriticalSection(&g_heap_lock);
    auto it = g_audio_blocks.find(reinterpret_cast<uintptr_t>(p));
    if (it == g_audio_blocks.end()) {
        LeaveCriticalSection(&g_heap_lock);
        return false;
    }
    uintptr_t raw = it->second.first;
    g_audio_live_bytes -= it->second.second;
    g_audio_blocks.erase(it);
    LeaveCriticalSection(&g_heap_lock);
    reinterpret_cast<CrtFreeFn>(Rva(addr::kCrtFree))(reinterpret_cast<void*>(raw));
    return true;
}

// Called when the CRT frees `raw` (the engine's delete frees audio blocks that way).
void AudioForgetRaw(uintptr_t raw) {
    for (uintptr_t user = raw + 4; user <= raw + 8; ++user) {
        auto it = g_audio_blocks.find(user);
        if (it != g_audio_blocks.end() && it->second.first == raw) {
            g_audio_live_bytes -= it->second.second;
            g_audio_blocks.erase(it);
            return;
        }
    }
}

uint32_t AudioSize(void* p) {
    EnterCriticalSection(&g_heap_lock);
    auto it = g_audio_blocks.find(reinterpret_cast<uintptr_t>(p));
    uint32_t n = it == g_audio_blocks.end() ? 0 : it->second.second;
    LeaveCriticalSection(&g_heap_lock);
    return n;
}

// The engine's own heaps (RFixedSizeHeap / RFreeSizeHeap, dlmalloc-style arenas carved
// out at startup: "Main", "Device Heap", "RANI Anime Data", ...). Most game objects
// live here, not in the CRT heap.
using RAllocFn = void*(__fastcall*)(void* self, void* edx, uint32_t size, uint32_t align);
using RFreeFn = void(__fastcall*)(void* self, void* edx, void* p);
using RReallocFn = void*(__fastcall*)(void* self, void* edx, void* p, uint32_t size, uint32_t align);
RAllocFn g_fixed_alloc = nullptr, g_free_alloc = nullptr;
RFreeFn g_fixed_free = nullptr, g_free_free = nullptr;
RReallocFn g_fixed_realloc = nullptr;

void BlockChanges(uintptr_t addr, const Block* now);
void Track(void* self, void* p, uint32_t size) {
    EnterCriticalSection(&g_heap_lock);
    if (std::find(g_heaps_seen.begin(), g_heaps_seen.end(), uintptr_t(self)) == g_heaps_seen.end())
        g_heaps_seen.push_back(uintptr_t(self));
    Block b{size, GetCurrentThreadId(), ++g_seq, reinterpret_cast<uintptr_t>(self)};
    BlockChanges(reinterpret_cast<uintptr_t>(p), &b);
    g_blocks[reinterpret_cast<uintptr_t>(p)] = b;
    LeaveCriticalSection(&g_heap_lock);
}
uint32_t BlockSize(void* p, uint32_t* seq) {
    EnterCriticalSection(&g_heap_lock);
    auto it = g_blocks.find(reinterpret_cast<uintptr_t>(p));
    uint32_t n = it == g_blocks.end() ? 0 : it->second.size;
    if (n) *seq = it->second.seq;
    LeaveCriticalSection(&g_heap_lock);
    return n;
}
void Untrack(void* p) {
    EnterCriticalSection(&g_heap_lock);
    BlockChanges(reinterpret_cast<uintptr_t>(p), nullptr);
    g_blocks.erase(reinterpret_cast<uintptr_t>(p));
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
bool OtherThreadOnline(const char* what, void* frame) {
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
bool OutsideSaves() { return g_allocate_outside && g_keeping && GetCurrentThreadId() == g_game_thread; }

// Their frees wait for the end of the round, so that only the game's thread changes the engine's
// heaps while states are saved and loaded.
struct LateFree {
    void* heap;
    void* p;
    uint32_t seq;
    void(__fastcall* free)(void*, void*, void*);
};
std::vector<LateFree> g_late_frees;  // under g_heap_lock
bool FreeLater(void* self, void* p, void(__fastcall* free)(void*, void*, void*), void* frame) {
    if (!OtherThreadOnline("free of saved memory", frame)) return false;
    EnterCriticalSection(&g_heap_lock);
    bool later = g_keeping;
    if (later) {
        auto it = g_blocks.find(reinterpret_cast<uintptr_t>(p));
        g_late_frees.push_back({self, p, it == g_blocks.end() ? 0 : it->second.seq, free});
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
    bool missed() const { return missed_; }

private:
    bool taken_ = false, missed_ = false;
};

void* __fastcall FixedAlloc(void* self, void* edx, uint32_t size, uint32_t align) {
    if (InAudio() || OutsideSaves() || OtherThreadOnline("alloc", __builtin_frame_address(0))) return AudioAlloc(size, align);
    void* p = g_fixed_alloc(self, edx, size, align);
    if (p) Track(self, p, size);
    return p;
}
// After a load, log which C++ objects get freed (and by whom) for a few seconds.
volatile LONG g_trace_frees = 0;  // remaining log lines
uint32_t g_trace_until_tick = 0;
uint32_t g_last_load_tick = 0;
uint32_t g_tick = 0;
const char* HeapName(uintptr_t heap);
// Game-code return addresses (as RVAs) along the EBP chain starting at `frame`.
void GameStack(void* frame, char* buf, size_t cap) {
    int n = 0, len = 0;
    buf[0] = 0;
    uint32_t lo = GameBase() + 0x1000, hi = GameBase() + 0x44E000;
    auto* fp = static_cast<uint32_t*>(frame);
    for (int depth = 0; depth < 48 && n < 14; ++depth) {
        if (!Readable(reinterpret_cast<uintptr_t>(fp), 8)) break;
        uint32_t ret = fp[1];
        if (ret >= lo && ret < hi) {
            len += snprintf(buf + len, cap - len, " %06x", ret - GameBase());
            ++n;
        }
        auto* next = reinterpret_cast<uint32_t*>(fp[0]);
        if (next <= fp || reinterpret_cast<uintptr_t>(next) - reinterpret_cast<uintptr_t>(fp) > 0x100000) break;
        fp = next;
    }
}

// dlmalloc aborts the game on a bad free (double free). Catch those first: log who did it
// and skip the free (leaking the block is harmless for a test).
volatile LONG g_bad_free_logs = 40;
bool BadFree(void* self, void* p) {
    uintptr_t heap = reinterpret_cast<uintptr_t>(self);
    uintptr_t base = *reinterpret_cast<uint32_t*>(heap + 0x34);
    uint32_t size = *reinterpret_cast<uint32_t*>(heap + 0x38);
    uintptr_t u = reinterpret_cast<uintptr_t>(p);
    if (u < base + 16 || u >= base + size) return false;  // not in the arena: let dlmalloc decide
    uint32_t head = *reinterpret_cast<uint32_t*>(u - 4);
    if (head & 2) return false;  // chunk in use: a normal free
    if (InterlockedDecrement(&g_bad_free_logs) >= 0) {
        char buf[200];
        GameStack(__builtin_frame_address(0), buf, sizeof(buf));
        Log("  BAD FREE (chunk already free) tick %u thread %lu: %p head %#x heap %s |%s", g_tick,
            GetCurrentThreadId(), p, head, HeapName(heap), buf);
    }
    return true;
}

uint32_t g_trace_seq = 0;  // only blocks that already existed at the save
uint32_t BlockSize(void* p, uint32_t* seq);
void TraceFree(void* p) {
    if (g_trace_frees <= 0 || g_tick > g_trace_until_tick) return;
    uint32_t seq = 0;
    uint32_t size = BlockSize(p, &seq);
    if (!size || seq > g_trace_seq) return;
    const char* cls = ClassNameOf(reinterpret_cast<uintptr_t>(p));
    if (!cls && size < 1024) return;
    if (InterlockedDecrement(&g_trace_frees) < 0) return;
    char buf[200];
    GameStack(__builtin_frame_address(0), buf, sizeof(buf));
    Log("  free tick %u thread %lu: %p %u bytes %s |%s", g_tick, GetCurrentThreadId(), p, size,
        cls ? cls : "-", buf);
}

void __fastcall FixedFree(void* self, void* edx, void* p) {
    if (p && BadFree(self, p)) return;
    if (p) TraceFree(p);
    if (p && AudioFree(p)) return;
    if (p && FreeLater(self, p, &FixedFree, __builtin_frame_address(0))) return;
    if (p) Untrack(p);
    g_fixed_free(self, edx, p);
}
void* __fastcall FixedRealloc(void* self, void* edx, void* p, uint32_t size, uint32_t align) {
    if (uint32_t old = p ? AudioSize(p) : 0) {
        // Block lives in the audio heap: keep it there.
        void* q = AudioAlloc(size, align);
        if (q) {
            std::memcpy(q, p, std::min(old, size));
            AudioFree(p);
        }
        return q;
    }
    if (InAudio() && !p) return AudioAlloc(size, align);
    if (OtherThreadOnline("realloc", __builtin_frame_address(0))) {
        uint32_t seq = 0, old = p ? BlockSize(p, &seq) : 0;
        void* q = AudioAlloc(size, align);
        if (q && old) {
            std::memcpy(q, p, std::min(old, size));
            FixedFree(self, edx, p);
        }
        return q;
    }
    void* q = g_fixed_realloc(self, edx, p, size, align);
    if (q) {
        if (p) Untrack(p);
        Track(self, q, size);
    }
    return q;
}
void* __fastcall FreeSizeAlloc(void* self, void* edx, uint32_t size, uint32_t align) {
    if (InAudio() || OutsideSaves() || OtherThreadOnline("alloc", __builtin_frame_address(0))) return AudioAlloc(size, align);
    void* p = g_free_alloc(self, edx, size, align);
    if (p) Track(self, p, size);
    return p;
}
void __fastcall FreeSizeFree(void* self, void* edx, void* p) {
    if (p && BadFree(self, p)) return;
    if (p) TraceFree(p);
    if (p && AudioFree(p)) return;
    if (p && FreeLater(self, p, &FreeSizeFree, __builtin_frame_address(0))) return;
    if (p) Untrack(p);
    g_free_free(self, edx, p);
}

template <typename T>
bool Hook(uint32_t rva, T detour, T* orig, const char* name) {
    void* target = reinterpret_cast<void*>(Rva(rva));
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(detour),
                                reinterpret_cast<void**>(orig));
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) Log("state: hook %s failed: %s", name, MH_StatusToString(s));
    return s == MH_OK;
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

const char* HeapName(uintptr_t heap) {
    if (!heap) return "CRT";
    // RHeap stores its name (max 15 chars) at +0x20.
    const char* n = reinterpret_cast<const char*>(heap + 0x20);
    return n[0] ? n : "?";
}

// From bsrollback.ini: "Name" or "Name:KB" (KB = biggest block saved in that heap).
char g_arena_heaps[256] = "Main:1048576,Device Heap:256";
bool ArenaEntry(uintptr_t heap, uint32_t* max_block) {
    const char* name = HeapName(heap);
    size_t len = std::strlen(name);
    for (const char* p = g_arena_heaps; *p;) {
        const char* comma = std::strchr(p, ',');
        size_t n = comma ? size_t(comma - p) : std::strlen(p);
        const char* colon = static_cast<const char*>(std::memchr(p, ':', n));
        size_t name_len = colon ? size_t(colon - p) : n;
        if (name_len == len && std::strncmp(p, name, len) == 0) {
            *max_block = colon ? uint32_t(atoi(colon + 1)) * 1024u : 1u << 30;
            return true;
        }
        if (!comma) break;
        p = comma + 1;
    }
    return false;
}

// Called with g_heap_lock held, before every change to g_blocks. `now` is nullptr for a free.
void BlockChanges(uintptr_t addr, const Block* now) {
    if (g_saves.empty()) return;
    auto it = g_blocks.find(addr);
    const Block* was = it == g_blocks.end() ? nullptr : &it->second;
    for (auto& a : g_arenas) {
        if (!((was && was->heap == a.heap) || (now && now->heap == a.heap))) continue;
        g_saves.back().blocks_before.try_emplace(addr, was ? *was : Block{kNoBlock, 0, 0, 0});
        if (was && was->size > a.max_block && a.big.erase(addr)) a.freed.push_back({addr, was->size});
        if (now && now->size > a.max_block) a.big[addr] = now->size;
        return;
    }
}

// RFixedSizeHeap layout: +0x08 lock, +0x34 arena base, +0x38 arena size, +0x3C mspace.
// dlmalloc mstate: +0x18 top chunk.
CRITICAL_SECTION* HeapLock(uintptr_t heap) { return reinterpret_cast<CRITICAL_SECTION*>(heap + 0x8); }

bool ArenaExtent(uintptr_t heap, uintptr_t* begin, uintptr_t* end) {
    uintptr_t base = *reinterpret_cast<uint32_t*>(heap + 0x34);
    uint32_t size = *reinterpret_cast<uint32_t*>(heap + 0x38);
    uintptr_t m = *reinterpret_cast<uint32_t*>(heap + 0x3C);
    if (!base || !size || m < base || m >= base + size) return false;
    uintptr_t top = *reinterpret_cast<uint32_t*>(m + 0x18);
    if (top < base || top >= base + size) return false;
    *begin = base;
    *end = std::min<uintptr_t>(top + 64, base + size);  // include the top chunk header
    return true;
}

uintptr_t PageDown(uintptr_t a) { return a & ~uintptr_t(kPageSize - 1); }
uintptr_t PageUp(uintptr_t a) { return PageDown(a + kPageSize - 1); }

// Tracks the pages of [begin, end) that aren't entirely inside a big block.
void TrackPages(Arena& a, uintptr_t begin, uintptr_t end) {
    begin = PageDown(begin);
    end = PageUp(end);
    // Ask about nearby ranges in one go: a query costs more than a few hundred clean pages.
    constexpr uint32_t kMergeGap = 128 * kPageSize;
    auto add = [&](uintptr_t from, uintptr_t to) {
        for (uintptr_t p = from; p < to; p += kPageSize) g_store.Track(a.region, uint32_t((p - a.first) / kPageSize));
        // Rollbacks free the same block again and again, so most of this is covered already.
        AddRun(a.runs, {from, uint32_t(to - from)}, kMergeGap);
    };
    uintptr_t cur = begin;
    auto it = a.big.lower_bound(begin);
    if (it != a.big.begin()) --it;
    for (; it != a.big.end() && it->first < end; ++it) {
        uintptr_t in = PageUp(it->first), out = PageDown(it->first + it->second);
        if (out <= in || out <= cur) continue;
        if (in > cur) add(cur, std::min(in, end));
        cur = std::max(cur, out);
    }
    if (cur < end) add(cur, end);
}

// The whole pages inside a big block.
Range InnerPages(uintptr_t addr, uint32_t size) {
    uintptr_t in = PageUp(addr), out = PageDown(addr + size);
    return {in, out > in ? uint32_t(out - in) : 0};
}
void AddPages(std::vector<uintptr_t>& pages, Range r) {
    for (uint32_t off = 0; off < r.size; off += kPageSize) pages.push_back(r.addr + off);
}

// Removes the pages inside big blocks. They can be tracked, if the memory was in other use
// before (the game frees and allocates its 8 MB textures between rounds), but their contents
// aren't saved.
void DropBigBlocks(std::vector<uintptr_t>& pages) {
    for (auto& a : g_arenas) {
        auto next = a.big.end();  // the first block after `last`
        uintptr_t last = ~uintptr_t(0);
        std::erase_if(pages, [&](uintptr_t p) {
            if (p < a.first || p >= a.tracked_end) return false;
            if (p < last) next = a.big.upper_bound(p);
            while (next != a.big.end() && next->first <= p) ++next;
            last = p;
            if (next == a.big.begin()) return false;
            auto& [addr, size] = *std::prev(next);
            return p + kPageSize <= addr + size;
        });
    }
}

void TakeDirty(std::vector<uintptr_t>& dirty) {
    dirty.clear();
    for (uintptr_t p = g_data_start; p < g_data_start + g_data_size; p += kPageSize) dirty.push_back(p);
    for (auto& a : g_arenas)
        for (auto& r : a.runs)
            if (!a.watched || !TakeWrittenPages(r.addr, r.size, dirty))
                for (uint32_t off = 0; off < r.size; off += kPageSize) dirty.push_back(r.addr + off);
}

// Starts over with the current heaps. Caller holds g_heap_lock and the heap locks.
void StartTracking(const std::vector<uintptr_t>& heaps) {
    g_store.Reset();
    g_saves.clear();
    g_arenas.clear();
    size_t data = g_store.AddRegion(g_data_start, uint32_t(PageUp(g_data_size) / kPageSize));
    for (uint32_t p = 0; p < PageUp(g_data_size) / kPageSize; ++p) g_store.Track(data, p);
    for (uintptr_t heap : heaps) {
        Arena a;
        uintptr_t begin, end;
        a.heap = heap;
        if (!ArenaEntry(heap, &a.max_block)) continue;
        if (!ArenaExtent(heap, &begin, &end)) {
            Log("  arena %s: bad layout, not saved", HeapName(heap));
            continue;
        }
        uint32_t size = *reinterpret_cast<uint32_t*>(heap + 0x38);
        a.first = PageDown(begin);
        a.region = g_store.AddRegion(a.first, uint32_t((PageUp(begin + size) - a.first) / kPageSize));
        a.watched = IsWatched(a.first, uint32_t(end - a.first));
        for (auto& [addr, b] : g_blocks)
            if (b.heap == heap && b.size > a.max_block) a.big[addr] = b.size;
        // Forget old writes first: anything written while we copy is then found by the next save.
        std::vector<uintptr_t> old;
        if (a.watched) TakeWrittenPages(a.first, uint32_t(PageUp(end) - a.first), old);
        size_t before = g_store.PageCount();
        TrackPages(a, begin, end);
        a.tracked_end = PageUp(end);
        Log("  arena %-12s %#x-%#x: %zu KB saved, %zu big blocks skipped, %zu ranges, %s", HeapName(heap),
            (unsigned)begin, (unsigned)end, (g_store.PageCount() - before) * kPageSize / 1024, a.big.size(),
            a.runs.size(), a.watched ? "watched for writes" : "NOT watched, comparing everything");
        g_arenas.push_back(std::move(a));
    }
}

// Memory that came into use since the last save: past the old top, or from freed big blocks.
// What was in a big block wasn't saved, so all of it counts as changed now.
void TrackNewMemory(std::vector<uintptr_t>& dirty) {
    for (auto& a : g_arenas) {
        uintptr_t begin, end;
        if (ArenaExtent(a.heap, &begin, &end) && PageUp(end) > a.tracked_end) {
            uintptr_t from = a.tracked_end;
            a.tracked_end = PageUp(end);
            TrackPages(a, from, a.tracked_end);
        }
        std::vector<Range> freed = std::move(a.freed);
        a.freed.clear();
        for (auto& r : freed) {
            TrackPages(a, r.addr, r.addr + r.size);
            AddPages(dirty, InnerPages(r.addr, r.size));
        }
    }
}

bool FindDataSection() {
    auto base = GameBase();
    auto* dos = reinterpret_cast<IMAGE_DOS_HEADER*>(base);
    auto* nt = reinterpret_cast<IMAGE_NT_HEADERS32*>(base + dos->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (std::memcmp(sec->Name, ".data", 6) == 0) {
            g_data_start = base + sec->VirtualAddress;
            g_data_size = sec->Misc.VirtualSize;
            return true;
        }
    }
    return false;
}

bool Restored(uintptr_t p) { return g_store.Contains(p); }

bool ReadSaved(uintptr_t p, void* out, uint32_t n) { return g_store.Read(p, out, n); }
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
};
using RefMap = std::unordered_map<uintptr_t, RefInfo>;

// GameApp lives on WinMain's stack, outside every heap, yet holds containers and pointers
// into the Main heap. The fields below 0xD0 belong to the engine base class (frame timing)
// and must keep running, so they are left alone.
constexpr uint32_t kAppFirst = 0xD0, kAppEnd = 0x7D4;
// Counts ticks; flashing colors and texts follow it. The engine's loop adds 1 after each
// GameApp::tick, so ticks we run ourselves must do the same.
uint32_t& TickCounter() { return *reinterpret_cast<uint32_t*>(g_app + 0x50); }

struct RootStats {
    size_t voices = 0, voices_outside = 0, states_outside = 0, audio_blocks = 0, words = 0;
};

// Runs on every load, so no Readable here: VirtualQuery is slow in heaps this big. The caller
// knows that the root is readable, and restored memory always is.
void ScanRoot(uintptr_t begin, uint32_t size, RefMap& out, RootStats& st) {
    auto* w = reinterpret_cast<const uint32_t*>(begin);
    for (uint32_t i = 0; i < size / 4; ++i) {
        uintptr_t v = w[i];
        ++st.words;
        if (v < 0x10000 || (v & 3) || !Restored(v) || !Restored(v + 7)) continue;
        uint32_t rc = reinterpret_cast<const uint32_t*>(v)[1];
        if (rc == 0 || rc > 100000 || !ClassNameOfVtable(*reinterpret_cast<const uint32_t*>(v))) continue;
        RefInfo& r = out[v];
        ++r.count;
        r.vtable = *reinterpret_cast<const uint32_t*>(v);
        r.live_rc = rc;
        r.from = begin + i * 4;
    }
}

// Call with the sound lock held.
void ScanAudioRefs(RefMap& out, RootStats& st) {
    out.clear();
    uintptr_t mgr = *reinterpret_cast<uint32_t*>(Rva(addr::kSoundManagerPtr));
    if (!mgr) return;
    ScanRoot(mgr, addr::kSoundManagerLockOffset, out, st);
    for (uint32_t i = 0; i < addr::kSoundVoiceCount; ++i) {
        uintptr_t voice = reinterpret_cast<uint32_t*>(mgr + addr::kSoundVoicesOffset)[i];
        if (!voice || !Readable(voice, 0x34)) continue;
        ++st.voices;
        if (!Restored(voice)) { ++st.voices_outside; ScanRoot(voice, 0x34, out, st); }
        uintptr_t state = *reinterpret_cast<uint32_t*>(voice + 0x28);
        if (state && !Restored(state) && Readable(state, 0x38)) { ++st.states_outside; ScanRoot(state, 0x38, out, st); }
    }
    EnterCriticalSection(&g_heap_lock);
    std::vector<std::pair<uintptr_t, uint32_t>> blocks;
    for (auto& [user, b] : g_audio_blocks) blocks.push_back({user, std::min<uint32_t>(b.second, 0x10000)});
    LeaveCriticalSection(&g_heap_lock);
    for (auto& [user, n] : blocks) { ++st.audio_blocks; ScanRoot(user, n, out, st); }
}

// Whether this sound data, or the samples object it points to (same layout as far as we
// compare), also exists in the state we are going back to.
bool SoundDataWasSaved(uintptr_t obj) {
    if (!obj || !Restored(obj) || !Restored(obj + 0x17)) return true;
    uint32_t was[6];
    bool saved = ReadSaved(obj, was, sizeof(was));
    auto* now = reinterpret_cast<const uint32_t*>(obj);
    // vtable, a sane refcount, and the same data pointers
    return saved && was[0] == now[0] && was[1] != 0 && was[1] <= 100000 && std::memcmp(was + 3, now + 3, 12) == 0;
}

// Ends sounds whose data doesn't exist (or is different data) in the saved state. Their
// voices would otherwise keep pointers to memory that is about to become something else.
// Runs before the restore, while everything is still consistent, with the sound lock held.
void StopSoundsNewerThanSave() {
    uintptr_t mgr = *reinterpret_cast<uint32_t*>(Rva(addr::kSoundManagerPtr));
    if (!mgr) return;
    using VoiceUpdateFn = void(__fastcall*)(void* voice, void* edx);
    auto update = reinterpret_cast<VoiceUpdateFn>(Rva(addr::kVoiceUpdate));
    auto newer = [](uint32_t obj) {
        return !SoundDataWasSaved(obj) || (obj && Restored(obj) && Restored(obj + 0x17) && !SoundDataWasSaved(*reinterpret_cast<uint32_t*>(obj + 0x0C)));
    };
    size_t stopped = 0, left = 0;
    for (uint32_t i = 0; i < addr::kSoundVoiceCount; ++i) {
        uint32_t voice = reinterpret_cast<uint32_t*>(mgr + addr::kSoundVoicesOffset)[i];
        if (!voice || !Readable(voice, 0x38)) continue;
        auto* v = reinterpret_cast<uint32_t*>(voice);
        uint32_t state = v[0x28 / 4];
        bool has_state = state && Readable(state, 0x38);
        auto* st = reinterpret_cast<uint32_t*>(state);
        if (!newer(v[1]) && !(has_state && newer(st[1]))) continue;
        if (!has_state) { ++left; continue; }
        st[0x28 / 4] = 0;  // don't queue the next loop
        st[0x30 / 4] = 1;  // "finished": destroy it on this update
        update(reinterpret_cast<void*>(voice), nullptr);
        if (v[0x28 / 4] || newer(v[1])) ++left; else ++stopped;
    }
    if ((stopped || left) && g_verbose)
        Log("LOAD: ended %zu sounds that started after the save, %zu could not be ended", stopped, left);
}

// Compares GameApp with the save, logs what changed, and restores it.
void LoadApp(const SaveInfo& s) {
    if (!g_app || s.app.size() != kAppEnd - kAppFirst) return;
    auto* now = reinterpret_cast<uint32_t*>(g_app + kAppFirst);
    auto* was = reinterpret_cast<const uint32_t*>(s.app.data());
    size_t changed = 0;
    for (uint32_t i = 0; i < (kAppEnd - kAppFirst) / 4; ++i) {
        if (now[i] == was[i]) continue;
        if (++changed <= 12 && g_verbose)
            Log("  GameApp+%#x: %08x -> saved %08x", kAppFirst + i * 4, now[i], was[i]);
    }
    if (changed && g_verbose) Log("LOAD: %zu GameApp fields had changed since the save", changed);
    std::memcpy(now, was, s.app.size());
    TickCounter() = s.tick_counter;
    CurrentLineWait() = s.line_wait;
}

// WinMain keeps the engine's singletons (graphics adapter, input manager, GameApp, ...) as
// locals. Offsets are relative to its ebp, which we get from GameApp's position.
constexpr int kFrameBegin = -0x3BCC, kFrameEnd = -0x14;
constexpr int kGameAppOffset = -0x1558, kHeapManagerOffset = -0x3A90;

uintptr_t WinMainEbp() {
    if (!g_app) return 0;
    uintptr_t ebp = g_app - kGameAppOffset;
    return *reinterpret_cast<uint32_t*>(Rva(addr::kHeapManagerPtr)) == ebp + kHeapManagerOffset ? ebp : 0;
}

// Parts of the frame that must keep their live state.
bool FrameKeepLive(int off) {
    return off < -0x3A28 ||                                      // sound manager, heap manager
           (off >= -0x860 && off < -0x67C) ||                    // the heap objects, input manager
           (off >= -0x628 && off < -0x2D8) ||                    // the 16 sound voices
           (off >= -0x2E28 && off < kGameAppOffset) ||           // input devices
           (off >= kGameAppOffset && off < kGameAppOffset + int(kAppEnd));  // LoadApp does this
}

void SaveFrame(SaveInfo& s) {
    s.frame.clear();
    uintptr_t ebp = WinMainEbp();
    if (!ebp) { Log("  WinMain frame not found, not saved"); return; }
    s.frame.assign(reinterpret_cast<uint32_t*>(ebp + kFrameBegin), reinterpret_cast<uint32_t*>(ebp + kFrameEnd));
}

// Restores the fields that point (now or at the save) into saved memory: their live values
// may refer to objects that no longer exist. Other changed fields are only logged.
void LoadFrame(const SaveInfo& s) {
    uintptr_t ebp = WinMainEbp();
    if (!ebp || s.frame.empty()) return;
    auto* now = reinterpret_cast<uint32_t*>(ebp + kFrameBegin);
    size_t restored = 0, other = 0;
    for (size_t i = 0; i < s.frame.size(); ++i) {
        int off = kFrameBegin + int(i * 4);
        if (now[i] == s.frame[i] || FrameKeepLive(off)) continue;
        bool pointer = Restored(now[i]) || Restored(s.frame[i]);
        if (++(pointer ? restored : other) <= 16 && g_verbose)
            Log("  WinMain ebp-%#x: %08x, saved %08x%s", -off, now[i], s.frame[i],
                pointer ? " (pointer, restored)" : " (left alone)");
        if (pointer) now[i] = s.frame[i];
    }
    if ((restored || other) && g_verbose)
        Log("LOAD: WinMain frame: %zu pointers restored, %zu other fields changed", restored, other);
}

CRITICAL_SECTION* SoundLockCs() { return reinterpret_cast<CRITICAL_SECTION*>(SoundLock()); }

// Memory in .data that belongs to the sound system: the list of running fades (head, tail,
// count). Its nodes live in the audio heap, which a load doesn't touch, so neither may this.
Range SoundFadeList() { return {Rva(addr::kSoundFadeList), 12}; }

// Slow self-check (ini checks=1): every tracked page must equal the newest save, except where
// `holes` says otherwise. A page that doesn't was written without the system telling us, or
// just now by another thread.
void CheckAgainstStore(const char* when, std::vector<Range> holes) {
    NormalizeRanges(holes);
    size_t bad = 0;
    std::vector<uint8_t> want(kPageSize);
    g_store.ForEachPage([&](uintptr_t addr, const uint8_t* saved) {
        auto* live = reinterpret_cast<uint8_t*>(addr);
        if (std::memcmp(live, saved, kPageSize) == 0) return;
        std::vector<uintptr_t> page{addr};
        DropBigBlocks(page);
        if (page.empty()) return;
        std::memcpy(want.data(), live, kPageSize);
        uint32_t first = kPageSize;
        for (uint32_t i = 0; i < kPageSize && first == kPageSize; i += 4) {
            uintptr_t p = addr + i;
            if (std::memcmp(&want[i], saved + i, 4) == 0) continue;
            auto h = std::upper_bound(holes.begin(), holes.end(), p,
                                      [](uintptr_t v, const Range& r) { return v < r.addr + r.size; });
            if (h == holes.end() || h->addr > p) first = i;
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
bool Save(size_t keep, bool may_skip = false) {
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
    for (uintptr_t h : heaps) EnterCriticalSection(HeapLock(h));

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
        TakeDirty(dirty);
        g_dirty_stats = {NowMs() - ask, dirty.size(), 0};
        TrackNewMemory(dirty);
        DropBigBlocks(dirty);
    }
    double found = NowMs();
    size_t changed = g_store.Save(dirty);
    g_dirty_stats.changed = changed;
    g_saves.emplace_back();
    SaveInfo& s = g_saves.back();
    s.tick = g_tick;
    s.seq = g_seq;
    s.number = g_save_number;
    s.app.assign(reinterpret_cast<uint8_t*>(g_app + kAppFirst), reinterpret_cast<uint8_t*>(g_app + kAppEnd));
    s.tick_counter = TickCounter();
    s.line_wait = CurrentLineWait();
    SaveFrame(s);
    s.sounds = PlayingSounds();
    SoundsAfterSave(s.number);
    g_store.Trim(keep);
    while (g_saves.size() > keep) g_saves.pop_front();
    double took = g_last_ms = NowMs() - start;
    if (g_checks && g_verbose) CheckAgainstStore("after save", {});

    for (auto h = heaps.rbegin(); h != heaps.rend(); ++h) LeaveCriticalSection(HeapLock(*h));
    LeaveCriticalSection(&g_heap_lock);
    if (sound_lock) LeaveCriticalSection(sound_lock);
    size_t ranges = 0;
    for (auto& a : g_arenas) ranges += a.runs.size();
    if (g_verbose)
        Log("SAVE at tick %u took %.2f ms (%.2f to find the changes): %zu of %zu pages changed, %zu ranges%s", g_tick, took,
            found - start, changed, g_store.PageCount(), ranges, fresh ? " (first save, copied everything)" : "");
    return true;
}

// Goes back to the save `back` saves ago (0 = newest).
bool Load(size_t back) {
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
    if (sound_lock) {
        SoundsBeforeLoad(g_saves[target].number, &SoundDataWasSaved);
        StopSoundsNewerThanSave();
        ScanAudioRefs(live_refs, live_stats);
    }

    // Hold the locks that guard what we are about to replace: every engine heap, and the
    // refcounts (0xA1DEF0) and sound data counters (0xA1F040) that the audio thread touches.
    EnterCriticalSection(&g_heap_lock);
    std::vector<uintptr_t> heaps = g_heaps_seen;
    for (uintptr_t h : heaps) EnterCriticalSection(HeapLock(h));
    auto* ref_lock = reinterpret_cast<CRITICAL_SECTION*>(Rva(addr::kRefCountLock));
    auto* sound_data_lock = reinterpret_cast<CRITICAL_SECTION*>(Rva(addr::kSoundDataLock));
    EnterCriticalSection(sound_data_lock);
    EnterCriticalSection(ref_lock);
    double prepared = NowMs();

    std::vector<Range> holes{SoundFadeList()};
    for (auto& k : g_kept) {  // before the block table goes back
        auto it = g_blocks.find(k.what.block);
        if (!k.seq || (it != g_blocks.end() && it->second.seq == k.seq))
            holes.insert(holes.end(), k.what.parts.begin(), k.what.parts.end());
    }

    TakeDirty(g_dirty);
    g_dirty_stats = {NowMs() - prepared, g_dirty.size(), 0};
    // Big blocks that are there now, or went away since the last save: no save knows what was
    // written into them. If that memory was something else in the save we go back to, all of it
    // has to go back.
    for (auto& a : g_arenas) {
        for (auto& r : a.freed) AddPages(g_dirty, InnerPages(r.addr, r.size));
        for (size_t i = g_saves.size(); i-- > target;)
            for (auto& [addr, was] : g_saves[i].blocks_before)
                if (auto big = a.big.find(addr); big != a.big.end())
                    AddPages(g_dirty, InnerPages(addr, big->second));
    }

    // Our block table must match the restored allocators.
    std::vector<Range> big_again;
    for (size_t i = g_saves.size(); i-- > target;) {
        for (auto& [addr, was] : g_saves[i].blocks_before) {
            auto it = g_blocks.find(addr);
            for (auto& a : g_arenas) {
                if (was.size != kNoBlock ? was.heap != a.heap : (it == g_blocks.end() || it->second.heap != a.heap))
                    continue;
                if (a.big.erase(addr)) a.freed.push_back({addr, it == g_blocks.end() ? 0 : it->second.size});
                if (was.size != kNoBlock && was.size > a.max_block) {
                    a.big[addr] = was.size;
                    big_again.push_back(InnerPages(addr, was.size));
                }
            }
            if (was.size == kNoBlock) { if (it != g_blocks.end()) g_blocks.erase(it); }
            else g_blocks[addr] = was;
        }
        g_saves[i].blocks_before.clear();
    }
    DropBigBlocks(g_dirty);
    g_store.AddDirty(g_dirty);
    for (auto& r : big_again) g_store.Skip(r.addr, r.addr + r.size);  // Rewind may have added these
    double found = NowMs();

    // Locks are never written: another thread can start waiting on one at any moment, and
    // overwriting it, even with a copy taken a moment ago, loses that waiter and breaks the
    // lock. A lock is skipped only if both the live and the saved bytes are a lock (in .data,
    // only the live ones): anything else at that address is ordinary data and must go back.
    int locks_checked = 0;
    for (uint32_t i = 0; i < kCsSlots; ++i) {
        uintptr_t cs = uint32_t(g_cs_table[i]);
        if (cs < 0x10000 || !(g_store.Pending(cs) || g_store.Pending(cs + sizeof(CRITICAL_SECTION) - 1))) continue;
        ++locks_checked;
        bool in_data = cs >= g_data_start && cs < g_data_start + g_data_size;
        auto* now = reinterpret_cast<const CRITICAL_SECTION*>(cs);
        CRITICAL_SECTION was;
        if (!ReadSaved(cs, &was, sizeof(was))) continue;
        if (LooksLikeLock(*now, cs) && (in_data || (was.DebugInfo == now->DebugInfo && LooksLikeLock(was, cs))))
            holes.push_back({cs, sizeof(CRITICAL_SECTION)});
    }
    NormalizeRanges(holes);
    double locks_done = NowMs();

    LoadApp(g_saves[target]);
    GraphicsUndoAfter(g_saves[target].number);
    LoadFrame(g_saves[target]);
    size_t written = g_store.Apply(holes);
    for (uintptr_t obj : FixPlayCounts(g_saves[target].sounds, &Restored))
        if (g_checks) holes.push_back({obj + 0x3C, 8});

    g_saves.resize(target + 1);

    // Never let a load lower the refcount of a sound object that exists both now and in the
    // restored state: voices still hold references. A too-high count only leaks; a too-low
    // one deletes sound data that is still playing.
    size_t raised = 0, orphans = 0;
    for (auto& [obj, r] : live_refs) {
        auto* o = reinterpret_cast<int32_t*>(obj);
        if (uint32_t(o[0]) != r.vtable || o[1] <= 0) {
            if (++orphans <= 8 && g_verbose)
                Log("  sound ref orphan %#x: refcount was %d, referenced from %#x", (unsigned)obj, int(r.live_rc),
                    (unsigned)r.from);
            continue;
        }
        if (g_checks) holes.push_back({obj + 4, 4});
        if (o[1] >= int32_t(r.live_rc)) continue;
        o[1] = int32_t(r.live_rc);
        ++raised;
    }
    double check_start = NowMs();
    g_load_parts = {prepared - start, found - prepared, check_start - found, 0, locks_done - found, locks_checked};
    if (g_checks && g_verbose) CheckAgainstStore("after load", holes);
    double check_ms = NowMs() - check_start;
    // After the check, because it changes some of the restored memory.
    GraphicsAfterLoad([](uintptr_t a, uint32_t n) { return g_store.Changed(a, n); });
    double took = g_last_ms = NowMs() - start - check_ms;
    g_load_parts.graphics = NowMs() - check_start - check_ms;
    LeaveCriticalSection(ref_lock);
    LeaveCriticalSection(sound_data_lock);
    for (auto h = heaps.rbegin(); h != heaps.rend(); ++h) LeaveCriticalSection(HeapLock(*h));
    LeaveCriticalSection(&g_heap_lock);
    if (sound_lock) LeaveCriticalSection(sound_lock);

    const SaveInfo& s = g_saves.back();
    if (g_verbose)
        Log("LOAD tick %u -> %u took %.2f ms (%.2f for sounds and locks): %zu pages written, %zu locks and sound "
            "lists left alone, %zu sound refcounts raised, %zu orphans", g_tick, s.tick, took, prepared - start,
            written, holes.size(), raised, orphans);
    if (g_verbose) LogGraphics();
    if (g_verbose) LogSounds();
    g_last_load_tick = g_tick;
    g_trace_seq = s.seq;
    g_trace_until_tick = g_tick + 180;
    return true;
}

#if BSR_TESTS
void LogStats() {
    EnterCriticalSection(&g_heap_lock);
    std::unordered_map<uint64_t, std::pair<size_t, size_t>> groups;
    for (auto& [addr, b] : g_blocks) {
        auto& t = groups[(uint64_t(b.thread) << 32) | uint32_t(b.heap)];
        ++t.first;
        t.second += b.size;
    }
    LeaveCriticalSection(&g_heap_lock);
    Log("heap stats (game thread %lu): audio heap %zu blocks live, %zu KB, %u allocations so far",
        g_game_thread, g_audio_blocks.size(), g_audio_live_bytes / 1024, g_audio_allocs);
    for (auto& [key, t] : groups)
        Log("  thread %lu heap %-16s: %zu blocks, %zu KB", (unsigned long)(key >> 32),
            HeapName(uintptr_t(key & 0xffffffff)), t.first, t.second / 1024);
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

BOOL WINAPI HookGetKeyboardState(PBYTE keys) {
    BOOL ok = g_real_get_keyboard_state(keys);
    if (ok && keys) {
        for (int vk : {VK_F4, VK_F5, VK_F6, VK_F7, VK_F8}) g_game_keys[vk] = keys[vk];
        InterlockedIncrement(&g_game_key_polls);
    }
    return ok;
}

struct Hotkey {
    int vk;
    const char* name;
    bool async_down = false, game_down = false;
    DWORD last = 0;
    uint32_t presses = 0;
};
Hotkey g_hotkeys[] = {{VK_F5, "F5"}, {VK_F6, "F6"}, {VK_F8, "F8"}, {VK_F7, "F7"}, {VK_F4, "F4"}, {VK_F3, "F3"}};

bool KeyPressed(Hotkey& k) {
    bool async_now = (GetAsyncKeyState(k.vk) & 0x8000) != 0;
    bool game_now = (g_game_keys[k.vk] & 0x80) != 0;
    bool async_edge = async_now && !k.async_down;
    bool game_edge = game_now && !k.game_down;
    k.async_down = async_now;
    k.game_down = game_now;
    if (!async_edge && !game_edge) return false;
    DWORD now = GetTickCount();
    if (k.presses && now - k.last < 150) return false;  // same press, seen by both sources
    k.last = now;
    ++k.presses;
    Log("hotkey %s (async %d, game keyboard %d)", k.name, async_edge, game_edge);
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
    bool f5 = KeyPressed(g_hotkeys[0]), f6 = KeyPressed(g_hotkeys[1]);
    bool f8 = KeyPressed(g_hotkeys[2]), f7 = KeyPressed(g_hotkeys[3]), f4 = KeyPressed(g_hotkeys[4]);
    bool f3 = KeyPressed(g_hotkeys[5]);
    if (!SyncTestRunning() && !StressRunning() && !NetplayRunning() && !OnlineSession()) {
        if (f5) Save(1);
        if (f6) Load(0);
        if (f7) SyncTestStart();
        if (f4) StressStart();
        if (f3) NetplayStressStart();
    }
    if (f8) LogStats();
}
#endif

void __fastcall TickHook(void* self, void* edx) {
    if (!g_game_thread) {
        // First tick: the game is fully started (imports resolved, CRT up), so this is
        // a safe moment to start tracking allocations.
        g_game_thread = GetCurrentThreadId();
        bool ok = PatchIat(addr::kIatHeapAlloc, &HookAlloc, &g_real_alloc) &&
                  PatchIat(addr::kIatHeapFree, &HookFree, &g_real_free) &&
                  PatchIat(addr::kIatHeapReAlloc, &HookReAlloc, &g_real_realloc);
        Log("game thread is %lu; heap tracking %s", g_game_thread, ok ? "on" : "FAILED");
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

double NowMs() {
    LARGE_INTEGER t, f;
    QueryPerformanceCounter(&t);
    QueryPerformanceFrequency(&f);
    return double(t.QuadPart) * 1000.0 / double(f.QuadPart);
}

void SaveState(size_t keep) { Save(keep); }
bool TrySaveState(size_t keep) { return Save(keep, true); }
double LastNetworkWaitMs() { return g_turn_last; }
bool InSavedMemory(uintptr_t addr) { return Restored(addr); }
bool LoadState(size_t back) { return Load(back); }
void SetVerbose(bool on) { g_verbose = on; }
double LastSaveLoadMs() { return g_last_ms; }
DirtyStats LastDirtyStats() { return g_dirty_stats; }
LoadParts LastLoadParts() { return g_load_parts; }

void ForgetSaves() {
    EnterCriticalSection(&g_heap_lock);
    g_saves.clear();  // the next save starts over
    LeaveCriticalSection(&g_heap_lock);
}

void AllocateOutsideSaves(bool on) { g_allocate_outside = on; }

void KeepBlocksLive(const std::vector<KeptBlock>& blocks) {
    EnterCriticalSection(&g_heap_lock);
    g_kept.clear();
    if (!blocks.empty()) {
        g_other_threads.clear();
        g_other_thread_calls = 0;
        g_turn_longest = 0;
        g_turn_missed = 0;
    }
    for (auto& b : blocks)
        if (auto it = g_blocks.find(b.block); it != g_blocks.end()) g_kept.push_back({b, it->second.seq});
        else g_kept.push_back({b, 0});  // made before we looked: never freed, as far as we know
    InterlockedExchange(&g_keeping, !g_kept.empty());
    std::vector<LateFree> frees;
    if (!g_keeping) frees.swap(g_late_frees);
    LeaveCriticalSection(&g_heap_lock);
    for (const LateFree& f : frees) {
        uint32_t seq = 0;
        BlockSize(f.p, &seq);
        if (seq == f.seq) f.free(f.heap, nullptr, f.p);  // otherwise a load took the block back
    }
}

void LogOtherThreads() {
    EnterCriticalSection(&g_heap_lock);
    size_t gone = 0;
    for (auto& k : g_kept) {
        auto it = g_blocks.find(k.what.block);
        gone += k.seq && (it == g_blocks.end() || it->second.seq != k.seq);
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

void ForEachSavedObject(const std::function<void(uintptr_t, const char*)>& f) {
    std::unordered_map<uint32_t, const char*> classes;  // vtable -> name or nullptr
    uint32_t lo = GameBase() + 0x44E000, hi = uint32_t(g_data_start);  // .rdata
    for (auto& a : g_arenas) {
        if (std::strcmp(HeapName(a.heap), "Main") != 0) continue;
        g_store.ForEachPage([&](uintptr_t addr, const uint8_t* saved) {
            if (addr < a.first || addr >= a.tracked_end) return;
            auto* w = reinterpret_cast<const uint32_t*>(saved);
            for (uint32_t i = 0; i < kPageSize / 4; ++i) {
                if (w[i] < lo || w[i] >= hi || (w[i] & 3)) continue;
                auto [it, fresh] = classes.try_emplace(w[i], nullptr);
                if (fresh) it->second = ClassNameOf(reinterpret_cast<uintptr_t>(&w[i]));
                if (it->second) f(addr + i * 4, it->second);
            }
        });
    }
}

void ForEachMainBlock(const std::function<void(uintptr_t, uint32_t)>& f) {
    EnterCriticalSection(&g_heap_lock);
    for (auto& [addr, b] : g_blocks)
        if (b.heap && b.size <= 256 * 1024 && std::strcmp(HeapName(b.heap), "Main") == 0) f(addr, b.size);
    LeaveCriticalSection(&g_heap_lock);
}

void LogDiffFromSave(const char* label, uint32_t addr) {
    if (g_saves.empty() || addr < 0x10000) return;
    constexpr uint32_t kBefore = 0x10, kSize = 0xA0;
    addr &= ~3u;
    uint32_t was[kSize / 4];
    if (!ReadSaved(addr - kBefore, was, kSize) || !Readable(addr - kBefore, kSize)) return;
    auto* now = reinterpret_cast<const uint32_t*>(addr - kBefore);
    Log("  memory at %s=%#x vs save (last load %u ticks ago), first words now %08x %08x %08x %08x, "
        "saved %08x %08x %08x %08x", label, addr, g_tick - g_last_load_tick, now[4], now[5], now[6],
        now[7], was[4], was[5], was[6], was[7]);
    int n = 0;
    for (uint32_t i = 0; i < kSize / 4 && n < 12; ++i)
        if (now[i] != was[i]) {
            Log("    %+d: %08x, saved %08x", int(i * 4) - int(kBefore), now[i], was[i]);
            ++n;
        }
    if (!n) Log("    identical to the save");
}

bool StateInit(const wchar_t* ini) {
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
        const LockFields f = FieldsOf(test);
        bool held = check();
        LeaveCriticalSection(&test);
        bool free = check();
        Log("state: lock check: idle %d, held %d, free again %d (all should be 1); held is count %d, repeats %d, "
            "thread %u, debug %#x", idle, held, free, int(f.count), int(f.recursion), unsigned(f.owner), unsigned(f.debug));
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

    bool ok = Hook(addr::kFixedHeapAlloc, &FixedAlloc, &g_fixed_alloc, "RFixedSizeHeap::alloc") &&
              Hook(addr::kFixedHeapFree, &FixedFree, &g_fixed_free, "RFixedSizeHeap::free") &&
              Hook(addr::kFixedHeapRealloc, &FixedRealloc, &g_fixed_realloc, "RFixedSizeHeap::realloc") &&
              Hook(addr::kFreeHeapAlloc, &FreeSizeAlloc, &g_free_alloc, "RFreeSizeHeap::alloc") &&
              Hook(addr::kFreeHeapFree, &FreeSizeFree, &g_free_free, "RFreeSizeHeap::free") &&
              Hook(addr::kNetWorkerStep, &NetworkStepHook, &g_network_step, "network thread") &&
              Hook(addr::kAppTick, &TickHook, &g_orig_tick, "GameApp::tick") &&
              Hook(addr::kCrtAbort, &AbortHook, &g_orig_abort, "abort");
    if (!ok) return false;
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

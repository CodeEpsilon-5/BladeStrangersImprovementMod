#include "freeze.h"

#include <windows.h>
#include <tlhelp32.h>

#include <MinHook.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "addresses.h"
#include "lock.h"
#include "log.h"
#include "online.h"

namespace bsr {
namespace {

constexpr DWORD kStalledMs = 5000;  // loading screens keep drawing, so this is not one of them
constexpr DWORD kPollMs = 500;
constexpr DWORD kHitchMs = 80;
constexpr int kMostHitches = 200;

volatile LONG g_frames = 0;
DWORD g_game_thread = 0;

// ---- Hangs
struct Snapshot {
    DWORD id;
    bool ok;
    CONTEXT ctx;
    uint32_t words;
    uint32_t stack[4096];
};
Snapshot g_snapshot;  // too big for a stack, and nothing may be allocated while a thread is stopped

// How much of [from, from + most) can be read.
size_t ReadableBytes(uintptr_t from, size_t most) {
    MEMORY_BASIC_INFORMATION m;
    if (!VirtualQuery(reinterpret_cast<void*>(from), &m, sizeof(m)) || m.State != MEM_COMMIT ||
        (m.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return 0;
    return std::min<size_t>(most, reinterpret_cast<uintptr_t>(m.BaseAddress) + m.RegionSize - from);
}

// The stopped thread may hold any lock, including the log's and the heap's: only copy here.
void Capture(DWORD id) {
    g_snapshot.id = id;
    g_snapshot.ok = false;
    g_snapshot.words = 0;
    HANDLE t = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, id);
    if (!t) return;
    if (SuspendThread(t) != DWORD(-1)) {
        g_snapshot.ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        if (GetThreadContext(t, &g_snapshot.ctx)) {
            g_snapshot.ok = true;
            uintptr_t sp = g_snapshot.ctx.Esp & ~3u;
            size_t bytes = ReadableBytes(sp, sizeof(g_snapshot.stack));
            std::memcpy(g_snapshot.stack, reinterpret_cast<const void*>(sp), bytes);
            g_snapshot.words = uint32_t(bytes / 4);
        }
        ResumeThread(t);
    }
    CloseHandle(t);
}

// "name+offset" if the address is in the code of a module.
bool DescribeCode(uint32_t a, char* out, size_t n) {
    MEMORY_BASIC_INFORMATION m;
    if (a < 0x10000 || !VirtualQuery(reinterpret_cast<void*>(uintptr_t(a)), &m, sizeof(m)) || m.Type != MEM_IMAGE ||
        !(m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    char path[MAX_PATH] = "?";
    GetModuleFileNameA(static_cast<HMODULE>(m.AllocationBase), path, MAX_PATH);
    const char* name = strrchr(path, '\\');
    snprintf(out, n, "%s+%#x", name ? name + 1 : path, a - uint32_t(uintptr_t(m.AllocationBase)));
    return true;
}

// A lock the thread may be waiting for: a CRITICAL_SECTION on its stack that another thread owns.
void LogLock(uint32_t a) {
    if ((a & 3) || a < 0x10000 || ReadableBytes(a, sizeof(CRITICAL_SECTION)) < sizeof(CRITICAL_SECTION)) return;
    CRITICAL_SECTION c;
    std::memcpy(&c, reinterpret_cast<const void*>(uintptr_t(a)), sizeof(c));
    DWORD owner = DWORD(uintptr_t(c.OwningThread));
    static const LockStyle style = ThisLockStyle();
    if (!IsHeldLock(FieldsOf(c), style) || owner == g_snapshot.id || c.SpinCount > 0x0FFFFFFF) return;
    HANDLE t = OpenThread(THREAD_QUERY_INFORMATION, FALSE, owner);
    if (!t) return;  // not a thread, so not a lock
    CloseHandle(t);
    Log("    lock %#x is held by thread %lu", a, owner);
}

void LogSnapshot() {
    const Snapshot& s = g_snapshot;
    if (!s.ok) {
        Log("  thread %lu: could not be read", s.id);
        return;
    }
    char where[300];
    if (!DescribeCode(s.ctx.Eip, where, sizeof(where))) snprintf(where, sizeof(where), "%#lx", s.ctx.Eip);
    Log("  thread %lu%s at %s", s.id, s.id == g_game_thread ? " (GAME)" : "", where);
    char line[1500];
    int used = 0, found = 0;
    line[0] = 0;
    for (uint32_t i = 0; i < s.words && found < 40 && used < int(sizeof(line)) - 320; ++i) {
        if (!DescribeCode(s.stack[i], where, sizeof(where))) continue;
        used += snprintf(line + used, sizeof(line) - size_t(used), " %s", where);
        ++found;
    }
    Log("    stack:%s", line);
    const uint32_t* end = s.stack + std::min<uint32_t>(s.words, 64);
    for (const uint32_t* w = s.stack; w != end; ++w)
        if (std::find(s.stack, w, *w) == w) LogLock(*w);
}

void LogAllThreads() {
    Capture(g_game_thread);
    LogSnapshot();
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (list == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 e = {};
    e.dwSize = sizeof(e);
    for (BOOL more = Thread32First(list, &e); more; more = Thread32Next(list, &e)) {
        if (e.th32OwnerProcessID != GetCurrentProcessId() || e.th32ThreadID == g_game_thread ||
            e.th32ThreadID == GetCurrentThreadId())
            continue;
        Capture(e.th32ThreadID);
        LogSnapshot();
    }
    CloseHandle(list);
}

DWORD WINAPI WatchThread(void*) {
    LONG last = 0;
    DWORD since = GetTickCount();
    bool stalled = false;
    int reports = 0;
    for (;;) {
        Sleep(kPollMs);
        DWORD now = GetTickCount();
        LONG frames = g_frames;
        if (frames != last || !frames) {
            if (stalled) Log("FREEZE: the game draws again after %lu ms", now - since);
            stalled = false;
            last = frames;
            since = now;
        } else if (!stalled && now - since >= kStalledMs) {
            stalled = true;
            if (++reports > 5) continue;
            Log("FREEZE: nothing drawn for %lu ms (frame %ld). Where the threads are:", now - since, frames);
            LogAllThreads();
            Sleep(1000);  // a second look at the game thread: stuck in one place, or running in circles?
            if (g_frames != frames) continue;
            Log("FREEZE: one second later:");
            Capture(g_game_thread);
            LogSnapshot();
        }
    }
}

// ---- The room screen (docs/findings.md, "The room screen")
constexpr uint32_t kRoomTick = 0x1084B0;  // LGameMode_onlineMode_room vtable: one tick, thiscall()
template <typename T>
T At(uintptr_t a) { return *reinterpret_cast<const T*>(a); }

struct RoomState {
    int32_t state, next, panel, session, status, type;
    uint8_t members, host, locked, input_locked, reopening, ready_wanted, ready, leaving, pass_sent, items;
    bool operator==(const RoomState&) const = default;
};

RoomState ReadRoom(uintptr_t screen) {
    RoomState r = {};
    r.state = At<int32_t>(screen + 0x14);
    r.next = At<int32_t>(screen + 0x20);
    r.panel = At<int32_t>(screen + 0x24);
    r.ready_wanted = At<uint8_t>(screen + 0x484);
    r.leaving = At<uint8_t>(screen + 0x486);
    r.ready = At<uint8_t>(screen + 0x4B8);
    r.reopening = At<uint8_t>(screen + 0x4BB);
    r.input_locked = At<uint8_t>(screen + 0x4BC);
    r.pass_sent = At<uint8_t>(screen + 0x4BD);
    r.items = uint8_t(At<int32_t>(screen + 0x7C4));
    r.session = r.status = r.type = -1;
    // Both are counted references, so they stay valid while the screen holds them.
    if (uint32_t session = At<uint32_t>(screen + 0x394)) r.session = At<int32_t>(session + 0x24);
    if (uint32_t room = At<uint32_t>(screen + 0x390)) {
        r.host = At<int32_t>(room + 0x10) == 1;
        r.type = At<int32_t>(room + 0x14);
        r.status = At<int32_t>(room + 0x18);
        r.members = At<uint8_t>(room + 0x20);
        r.locked = At<uint8_t>(room + 0x35);
    }
    return r;
}

void LogRoom(const RoomState& r, const char* note) {
    Log("room: state %#x (back to %#x, panel %d), session %#x, room status %d type %d locked %d, %d players, host %d | "
        "input locked %d, reopening %d, ready %d/%d, leaving %d, pass sent %d, %d items%s",
        r.state, r.next, r.panel, r.session, r.status, r.type, r.locked, r.members, r.host, r.input_locked, r.reopening,
        r.ready_wanted, r.ready, r.leaving, r.pass_sent, r.items, note);
}

using RoomTickFn = uint32_t(__fastcall*)(void* self, void* edx);
RoomTickFn g_orig_room_tick = nullptr;
uint32_t __fastcall RoomTickHook(void* self, void* edx) {
    uint32_t result = g_orig_room_tick(self, edx);
    static RoomState last = {};
    static DWORD changed = 0, reported = 0;
    static int budget = 0;  // some of these could flip every tick: at most 20 lines a second
    static DWORD second = 0;
    DWORD now = GetTickCount();
    if (now - second >= 1000) {
        second = now;
        budget = 20;
    }
    RoomState r = ReadRoom(reinterpret_cast<uintptr_t>(self));
    if (r.session == 0xB) r.session = 9;  // "a player card changed": a few times a second in every room
    if (r != last) {
        last = r;
        changed = reported = now;
        if (budget > 0 && budget--) LogRoom(r, "");
    } else if (now - reported >= 10000) {
        reported = now;
        char note[48];
        snprintf(note, sizeof(note), " | the same for %lu s", (now - changed) / 1000);
        LogRoom(r, note);
    }
    return result;
}

}  // namespace

void FreezeFrame() {
    if (!g_game_thread) g_game_thread = GetCurrentThreadId();
    InterlockedIncrement(&g_frames);

    // Short stalls while playing online, to find the ones players notice.
    static DWORD last = 0;
    static int logged = 0;
    const DWORD now = GetTickCount(), gap = now - last;
    if (last && gap >= kHitchMs && gap < kStalledMs && logged < kMostHitches && OnlineSession()) {
        ++logged;
        Log("hitch: %lu ms between two frames", gap);
    }
    last = now;
}

bool FreezeInit(bool hook_room) {
    HANDLE t = CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr);
    if (t) CloseHandle(t);
    if (!hook_room) return t != nullptr;
    void* target = reinterpret_cast<void*>(Rva(kRoomTick));
    MH_STATUS s = MH_CreateHook(target, reinterpret_cast<void*>(&RoomTickHook),
                                reinterpret_cast<void**>(&g_orig_room_tick));
    if (s == MH_OK) s = MH_EnableHook(target);
    if (s != MH_OK) Log("freeze: could not hook the room screen: %s", MH_StatusToString(s));
    return t && s == MH_OK;
}

}  // namespace bsr

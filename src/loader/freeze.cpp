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
#include "match_session.h"
#include "pointer.h"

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
auto ReadableBytes(uintptr_t from, size_t most) -> size_t {
    MEMORY_BASIC_INFORMATION memory;
    if (!VirtualQuery(AsPointer<void*>(from), &memory, sizeof(memory)) || memory.State != MEM_COMMIT ||
        (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return 0;
    return std::min<size_t>(most, reinterpret_cast<uintptr_t>(memory.BaseAddress) + memory.RegionSize - from);
}

// The stopped thread may hold any lock, including the log's and the heap's: only copy here.
void Capture(DWORD thread_id) {
    g_snapshot.id = thread_id;
    g_snapshot.ok = false;
    g_snapshot.words = 0;
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, thread_id);
    if (!thread) return;
    if (SuspendThread(thread) != DWORD(-1)) {
        g_snapshot.ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        if (GetThreadContext(thread, &g_snapshot.ctx)) {
            g_snapshot.ok = true;
            uintptr_t stack_pointer = g_snapshot.ctx.Esp & ~3u;
            size_t bytes = ReadableBytes(stack_pointer, sizeof(g_snapshot.stack));
            std::memcpy(g_snapshot.stack, AsPointer<const void*>(stack_pointer), bytes);
            g_snapshot.words = uint32_t(bytes / 4);
        }
        ResumeThread(thread);
    }
    CloseHandle(thread);
}

// "name+offset" if the address is in the code of a module.
auto DescribeCode(uint32_t address, char* out, size_t n) -> bool {
    MEMORY_BASIC_INFORMATION memory;
    if (address < 0x10000 || !VirtualQuery(AsPointer<void*>(uintptr_t(address)), &memory, sizeof(memory)) ||
        memory.Type != MEM_IMAGE ||
        !(memory.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)))
        return false;
    char path[MAX_PATH] = "?";
    GetModuleFileNameA(static_cast<HMODULE>(memory.AllocationBase), path, MAX_PATH);
    const char* name = strrchr(path, '\\');
    snprintf(out, n, "%s+%#x", name ? name + 1 : path, address - uint32_t(uintptr_t(memory.AllocationBase)));
    return true;
}

// A lock the thread may be waiting for: a CRITICAL_SECTION on its stack that another thread owns.
void LogLock(uint32_t address) {
    if ((address & 3) || address < 0x10000 ||
        ReadableBytes(address, sizeof(CRITICAL_SECTION)) < sizeof(CRITICAL_SECTION))
        return;
    CRITICAL_SECTION section;
    std::memcpy(&section, AsPointer<const void*>(uintptr_t(address)), sizeof(section));
    DWORD owner = DWORD(uintptr_t(section.OwningThread));
    static const LockStyle style = ThisLockStyle();
    if (!IsHeldLock(FieldsOf(section), style) || owner == g_snapshot.id || section.SpinCount > 0x0FFFFFFF) return;
    HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, owner);
    if (!thread) return;  // not a thread, so not a lock
    CloseHandle(thread);
    Log("    lock %#x is held by thread %lu", address, owner);
}

void LogSnapshot() {
    const Snapshot& snapshot = g_snapshot;
    if (!snapshot.ok) {
        Log("  thread %lu: could not be read", snapshot.id);
        return;
    }
    char where[300];
    if (!DescribeCode(snapshot.ctx.Eip, where, sizeof(where))) snprintf(where, sizeof(where), "%#lx", snapshot.ctx.Eip);
    Log("  thread %lu%s at %s", snapshot.id, snapshot.id == g_game_thread ? " (GAME)" : "", where);
    char line[1500];
    int used = 0, found = 0;
    line[0] = 0;
    for (uint32_t i = 0; i < snapshot.words && found < 40 && used < int(sizeof(line)) - 320; ++i) {
        if (!DescribeCode(snapshot.stack[i], where, sizeof(where))) continue;
        used += snprintf(line + used, sizeof(line) - size_t(used), " %s", where);
        ++found;
    }
    Log("    stack:%s", line);
    const uint32_t* end = snapshot.stack + std::min<uint32_t>(snapshot.words, 64);
    for (const uint32_t* word = snapshot.stack; word != end; ++word)
        if (std::find(snapshot.stack, word, *word) == word) LogLock(*word);
}

void LogAllThreads() {
    Capture(g_game_thread);
    LogSnapshot();
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (list == INVALID_HANDLE_VALUE) return;
    THREADENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(list, &entry); more; more = Thread32Next(list, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == g_game_thread ||
            entry.th32ThreadID == GetCurrentThreadId())
            continue;
        Capture(entry.th32ThreadID);
        LogSnapshot();
    }
    CloseHandle(list);
}

auto WINAPI WatchThread(void*) -> DWORD {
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
auto At(uintptr_t address) -> T { return *AsPointer<const T*>(address); }

struct RoomState {
    int32_t state, next, panel, session, status, type;
    uint8_t members, host, locked, input_locked, reopening, ready_wanted, ready, leaving, pass_sent, items;
    auto operator==(const RoomState&) const -> bool = default;
};

auto ReadRoom(uintptr_t screen) -> RoomState {
    RoomState room_state = {};
    room_state.state = At<int32_t>(screen + 0x14);
    room_state.next = At<int32_t>(screen + 0x20);
    room_state.panel = At<int32_t>(screen + 0x24);
    room_state.ready_wanted = At<uint8_t>(screen + 0x484);
    room_state.leaving = At<uint8_t>(screen + 0x486);
    room_state.ready = At<uint8_t>(screen + 0x4B8);
    room_state.reopening = At<uint8_t>(screen + 0x4BB);
    room_state.input_locked = At<uint8_t>(screen + 0x4BC);
    room_state.pass_sent = At<uint8_t>(screen + 0x4BD);
    room_state.items = uint8_t(At<int32_t>(screen + 0x7C4));
    room_state.session = room_state.status = room_state.type = -1;
    // Both are counted references, so they stay valid while the screen holds them.
    if (uint32_t session = At<uint32_t>(screen + 0x394)) room_state.session = At<int32_t>(session + 0x24);
    if (uint32_t room = At<uint32_t>(screen + 0x390)) {
        room_state.host = At<int32_t>(room + 0x10) == 1;
        room_state.type = At<int32_t>(room + 0x14);
        room_state.status = At<int32_t>(room + 0x18);
        room_state.members = At<uint8_t>(room + 0x20);
        room_state.locked = At<uint8_t>(room + 0x35);
    }
    return room_state;
}

void LogRoom(const RoomState& room, const char* note) {
    Log("room: state %#x (back to %#x, panel %d), session %#x, room status %d type %d locked %d, %d players, host %d | "
        "input locked %d, reopening %d, ready %d/%d, leaving %d, pass sent %d, %d items%s",
        room.state, room.next, room.panel, room.session, room.status, room.type, room.locked, room.members, room.host,
        room.input_locked, room.reopening, room.ready_wanted, room.ready, room.leaving, room.pass_sent, room.items,
        note);
}

using RoomTickFn = uint32_t(__fastcall*)(void* self, void* edx);
RoomTickFn g_orig_room_tick = nullptr;
auto __fastcall RoomTickHook(void* self, void* edx) -> uint32_t {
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
    RoomState room = ReadRoom(reinterpret_cast<uintptr_t>(self));
    if (room.session == 0xB) room.session = 9;  // "a player card changed": a few times a second in every room
    if (room != last) {
        last = room;
        changed = reported = now;
        if (budget > 0 && budget--) LogRoom(room, "");
    } else if (now - reported >= 10000) {
        reported = now;
        char note[48];
        snprintf(note, sizeof(note), " | the same for %lu s", (now - changed) / 1000);
        LogRoom(room, note);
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

auto FreezeInit(bool hook_room) -> bool {
    HANDLE thread = CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr);
    if (thread) CloseHandle(thread);
    if (!hook_room) return thread != nullptr;
    void* target = AsPointer<void*>(Rva(kRoomTick));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&RoomTickHook),
                                     reinterpret_cast<void**>(&g_orig_room_tick));
    if (status == MH_OK) status = MH_EnableHook(target);
    if (status != MH_OK) Log("freeze: could not hook the room screen: %s", MH_StatusToString(status));
    return thread && status == MH_OK;
}

}  // namespace bsr

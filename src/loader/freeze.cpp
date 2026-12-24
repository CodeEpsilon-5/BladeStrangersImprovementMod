#include "freeze.h"

#include <windows.h>
#include <tlhelp32.h>

#include <MinHook.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <span>

#include "addresses.h"
#include "lock.h"
#include "log.h"
#include "match_session.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr DWORD kSecondMs = 1000;
constexpr size_t kStackWords = 4096;
constexpr int kMostFrames = 40;                            // code addresses of one stack in the log
constexpr int kMostReports = 5;                            // freezes in the log
constexpr size_t kPlaceSize = 300, kLineSize = 1500, kNoteSize = 48;
constexpr int kPlaceRoom = 320;                            // for one more address in a line
constexpr ULONG_PTR kMostSpins = 0x0FFFFFFF;               // more than this isn't a lock
constexpr size_t kLockWords = 64;                          // how far up the stack to look for one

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
    std::array<uint32_t, kStackWords> stack;
};
Snapshot g_snapshot;  // too big for a stack, and nothing may be allocated while a thread is stopped

// How much of [from, from + most) can be read.
auto ReadableBytes(uintptr_t from, size_t most) -> size_t {
    MEMORY_BASIC_INFORMATION memory;
    if (VirtualQuery(AsPointer<void*>(from), &memory, sizeof(memory)) == 0 || memory.State != MEM_COMMIT ||
        (memory.Protect & (PAGE_NOACCESS | PAGE_GUARD)) != 0) {
        return 0;
    }
    return std::min<size_t>(most, reinterpret_cast<uintptr_t>(memory.BaseAddress) + memory.RegionSize - from);
}

// The stopped thread may hold any lock, including the log's and the heap's: only copy here.
void Capture(DWORD thread_id) {
    g_snapshot.id = thread_id;
    g_snapshot.ok = false;
    g_snapshot.words = 0;
    HANDLE thread = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT, FALSE, thread_id);
    if (thread == nullptr) { return; }
    if (SuspendThread(thread) != DWORD(-1)) {
        g_snapshot.ctx.ContextFlags = CONTEXT_CONTROL | CONTEXT_INTEGER;
        if (GetThreadContext(thread, &g_snapshot.ctx) != 0) {
            g_snapshot.ok = true;
            uintptr_t stack_pointer = g_snapshot.ctx.Esp & ~3U;
            size_t bytes = ReadableBytes(stack_pointer, sizeof(g_snapshot.stack));
            std::memcpy(g_snapshot.stack.data(), AsPointer<const void*>(stack_pointer), bytes);
            g_snapshot.words = uint32_t(bytes / 4);
        }
        ResumeThread(thread);
    }
    CloseHandle(thread);
}

// "name+offset" if the address is in the code of a module.
auto DescribeCode(uint32_t address, char* out, size_t n) -> bool {
    MEMORY_BASIC_INFORMATION memory;
    if (address < addr::kLowestAddress ||
        VirtualQuery(AsPointer<void*>(uintptr_t(address)), &memory, sizeof(memory)) == 0 || memory.Type != MEM_IMAGE ||
        (memory.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) == 0) {
        return false;
    }
    std::array<char, MAX_PATH> path = {"?"};
    GetModuleFileNameA(static_cast<HMODULE>(memory.AllocationBase), path.data(), MAX_PATH);
    const char* name = strrchr(path.data(), '\\');
    snprintf(out, n, "%s+%#x", name != nullptr ? name + 1 : path.data(),
             address - uint32_t(uintptr_t(memory.AllocationBase)));
    return true;
}

// A lock the thread may be waiting for: a CRITICAL_SECTION on its stack that another thread owns.
void LogLock(uint32_t address) {
    if ((address & 3) != 0 || address < addr::kLowestAddress ||
        ReadableBytes(address, sizeof(CRITICAL_SECTION)) < sizeof(CRITICAL_SECTION)) {
        return;
    }
    CRITICAL_SECTION section;
    std::memcpy(&section, AsPointer<const void*>(uintptr_t(address)), sizeof(section));
    auto owner = DWORD(uintptr_t(section.OwningThread));
    static const LockStyle style = ThisLockStyle();
    if (!IsHeldLock(FieldsOf(section), style) || owner == g_snapshot.id || section.SpinCount > kMostSpins) { return; }
    HANDLE thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, owner);
    if (thread == nullptr) {
        return;  // not a thread, so not a lock
    }
    CloseHandle(thread);
    Log("    lock %#x is held by thread %lu", address, owner);
}

void LogSnapshot() {
    const Snapshot& snapshot = g_snapshot;
    if (!snapshot.ok) {
        Log("  thread %lu: could not be read", snapshot.id);
        return;
    }
    std::array<char, kPlaceSize> where;
    if (!DescribeCode(snapshot.ctx.Eip, where.data(), where.size())) {
        snprintf(where.data(), where.size(), "%#lx", snapshot.ctx.Eip);
    }
    Log("  thread %lu%s at %s", snapshot.id, snapshot.id == g_game_thread ? " (GAME)" : "", where.data());
    std::array<char, kLineSize> line;
    int used = 0;
    int found = 0;
    line[0] = 0;
    for (uint32_t i = 0; i < snapshot.words && found < kMostFrames && used < int(line.size()) - kPlaceRoom; ++i) {
        if (!DescribeCode(snapshot.stack[i], where.data(), where.size())) { continue; }
        used += snprintf(line.data() + used, line.size() - size_t(used), " %s", where.data());
        ++found;
    }
    Log("    stack:%s", line.data());
    const auto newest = std::span(snapshot.stack).first(std::min<uint32_t>(snapshot.words, kLockWords));
    for (auto word = newest.begin(); word != newest.end(); ++word) {
        if (std::find(newest.begin(), word, *word) == word) { LogLock(*word); }
    }
}

void LogAllThreads() {
    Capture(g_game_thread);
    LogSnapshot();
    HANDLE list = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0);
    if (list == INVALID_HANDLE_VALUE) { return; }
    THREADENTRY32 entry = {};
    entry.dwSize = sizeof(entry);
    for (BOOL more = Thread32First(list, &entry); more != 0; more = Thread32Next(list, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == g_game_thread ||
            entry.th32ThreadID == GetCurrentThreadId()) {
            continue;
        }
        Capture(entry.th32ThreadID);
        LogSnapshot();
    }
    CloseHandle(list);
}

auto WINAPI WatchThread(void* /*unused*/) -> DWORD {
    LONG last = 0;
    DWORD since = GetTickCount();
    bool stalled = false;
    int reports = 0;
    for (;;) {
        Sleep(kPollMs);
        DWORD now = GetTickCount();
        LONG frames = g_frames;
        if (frames != last || frames == 0) {
            if (stalled) { Log("FREEZE: the game draws again after %lu ms", now - since); }
            stalled = false;
            last = frames;
            since = now;
        } else if (!stalled && now - since >= kStalledMs) {
            stalled = true;
            if (++reports > kMostReports) { continue; }
            Log("FREEZE: nothing drawn for %lu ms (frame %ld). Where the threads are:", now - since, frames);
            LogAllThreads();
            Sleep(kSecondMs);  // a second look at the game thread: stuck in one place, or running in circles?
            if (g_frames != frames) { continue; }
            Log("FREEZE: one second later:");
            Capture(g_game_thread);
            LogSnapshot();
        }
    }
}

// ---- The room screen (docs/findings.md, "The room screen")
// Fields of the screen:
constexpr uint32_t kScreenState = 0x14, kScreenNext = 0x20, kScreenPanel = 0x24, kScreenRoom = 0x390,
                   kScreenSession = 0x394;
constexpr uint32_t kScreenReadyWanted = 0x484, kScreenLeaving = 0x486, kScreenReady = 0x4B8, kScreenReopening = 0x4BB;
constexpr uint32_t kScreenInputLocked = 0x4BC, kScreenPassSent = 0x4BD, kScreenItems = 0x7C4;
// Of its session and its room:
constexpr uint32_t kSessionState = 0x24;
constexpr uint32_t kRoomOwner = 0x10, kRoomType = 0x14, kRoomStatus = 0x18, kRoomMembers = 0x20, kRoomLocked = 0x35;
constexpr int32_t kSessionReady = 9, kSessionCardChanged = 0xB;
constexpr int kMostRoomLines = 20;         // per second
constexpr DWORD kStillTheSameMs = 10000;  // when nothing changes, say so this often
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
    room_state.state = At<int32_t>(screen + kScreenState);
    room_state.next = At<int32_t>(screen + kScreenNext);
    room_state.panel = At<int32_t>(screen + kScreenPanel);
    room_state.ready_wanted = At<uint8_t>(screen + kScreenReadyWanted);
    room_state.leaving = At<uint8_t>(screen + kScreenLeaving);
    room_state.ready = At<uint8_t>(screen + kScreenReady);
    room_state.reopening = At<uint8_t>(screen + kScreenReopening);
    room_state.input_locked = At<uint8_t>(screen + kScreenInputLocked);
    room_state.pass_sent = At<uint8_t>(screen + kScreenPassSent);
    room_state.items = uint8_t(At<int32_t>(screen + kScreenItems));
    room_state.session = room_state.status = room_state.type = -1;
    // Both are counted references, so they stay valid while the screen holds them.
    if (auto session = At<uint32_t>(screen + kScreenSession)) {
        room_state.session = At<int32_t>(session + kSessionState);
    }
    if (auto room = At<uint32_t>(screen + kScreenRoom)) {
        room_state.host = static_cast<uint8_t>(At<int32_t>(room + kRoomOwner) == 1);
        room_state.type = At<int32_t>(room + kRoomType);
        room_state.status = At<int32_t>(room + kRoomStatus);
        room_state.members = At<uint8_t>(room + kRoomMembers);
        room_state.locked = At<uint8_t>(room + kRoomLocked);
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
    static DWORD changed = 0;
    static DWORD reported = 0;
    static int budget = 0;  // some of these could flip every tick
    static DWORD second = 0;
    DWORD now = GetTickCount();
    if (now - second >= kSecondMs) {
        second = now;
        budget = kMostRoomLines;
    }
    RoomState room = ReadRoom(reinterpret_cast<uintptr_t>(self));
    if (room.session == kSessionCardChanged) {
        room.session = kSessionReady;  // a few times a second in every room
    }
    if (room != last) {
        last = room;
        changed = reported = now;
        if (budget > 0) {
            --budget;
            LogRoom(room, "");
        }
    } else if (now - reported >= kStillTheSameMs) {
        reported = now;
        std::array<char, kNoteSize> note;
        snprintf(note.data(), note.size(), " | the same for %lu s", (now - changed) / kSecondMs);
        LogRoom(room, note.data());
    }
    return result;
}

}  // namespace

void FreezeFrame() {
    if (g_game_thread == 0) { g_game_thread = GetCurrentThreadId(); }
    InterlockedIncrement(&g_frames);

    // Short stalls while playing online, to find the ones players notice.
    static DWORD last = 0;
    static int logged = 0;
    const DWORD now = GetTickCount();
    const DWORD gap = now - last;
    if (last != 0 && gap >= kHitchMs && gap < kStalledMs && logged < kMostHitches && OnlineSession()) {
        ++logged;
        Log("hitch: %lu ms between two frames", gap);
    }
    last = now;
}

auto FreezeInit(bool hook_room) -> bool {
    HANDLE thread = CreateThread(nullptr, 0, WatchThread, nullptr, 0, nullptr);
    if (thread != nullptr) { CloseHandle(thread); }
    if (!hook_room) { return thread != nullptr; }
    void* target = AsPointer<void*>(Rva(kRoomTick));
    MH_STATUS status = MH_CreateHook(target, reinterpret_cast<void*>(&RoomTickHook),
                                     reinterpret_cast<void**>(&g_orig_room_tick));
    if (status == MH_OK) { status = MH_EnableHook(target); }
    if (status != MH_OK) { Log("freeze: could not hook the room screen: %s", MH_StatusToString(status)); }
    return thread != nullptr && status == MH_OK;
}

}  // namespace bsr

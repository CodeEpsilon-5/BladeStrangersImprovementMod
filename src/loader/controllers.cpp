#include "controllers.h"

#include <windows.h>
#include <mmsystem.h>

#include "addresses.h"
#include "iat.h"
#include "import.h"
#include "joystick_slots.h"
#include "log.h"
#include "menu.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr DWORD kOftenMs = 60000;  // reloads are frequent for this long, and rarer after it
constexpr DWORD kRarer = 5;

constexpr DWORD kScanMs = 250;
constexpr DWORD kReloadMs = 2000;

decltype(&joyGetPosEx) g_real_pos = nullptr;
decltype(&joyGetDevCapsW) g_real_caps = nullptr;

// All of this is the mod's own memory, so loading a state doesn't bring back an unplugged controller.
CRITICAL_SECTION g_lock;
JoystickSlots g_slots;  // under g_lock
HANDLE g_wake = nullptr;
volatile LONG g_lost_news = 0, g_back_news = 0;

struct Lock {
    Lock() { EnterCriticalSection(&g_lock); }
    ~Lock() { LeaveCriticalSection(&g_lock); }
};

auto ModelOf(const JOYCAPSW& caps) -> JoystickSlots::Model { return MAKELONG(caps.wMid, caps.wPid); }

// The system number to read for a game number, or -1 while that controller is lost.
auto RealFor(UINT_PTR game) -> int {
    Lock lock;
    return g_slots.Lost(static_cast<int>(game)) ? -1 : g_slots.Real(static_cast<int>(game));
}

auto WINAPI PosHook(UINT joystick_id, LPJOYINFOEX info) -> MMRESULT {
    if (joystick_id >= JoystickSlots::kCount) { return g_real_pos(joystick_id, info); }
    const int real = RealFor(joystick_id);
    if (real < 0) { return JOYERR_UNPLUGGED; }
    const MMRESULT result = g_real_pos(UINT(real), info);
    bool lost;
    {
        Lock lock;
        lost = g_slots.OnRead(static_cast<int>(joystick_id), result == JOYERR_NOERROR);
    }
    if (lost) {
        Log("controllers: %u lost (system number %d, error %u)", joystick_id, real, result);
        InterlockedExchange(&g_lost_news, 1);
        SetEvent(g_wake);
    }
    return result;
}

auto WINAPI CapsHook(UINT_PTR joystick_id, LPJOYCAPSW caps, UINT size) -> MMRESULT {
    if (joystick_id >= JoystickSlots::kCount) { return g_real_caps(joystick_id, caps, size); }
    const int real = RealFor(joystick_id);
    if (real < 0) { return JOYERR_UNPLUGGED; }
    const MMRESULT result = g_real_caps(UINT_PTR(real), caps, size);
    if (result == JOYERR_NOERROR) {
        Lock lock;
        g_slots.SetModel(static_cast<int>(joystick_id), ModelOf(*caps));
    }
    return result;
}

// Offers every controller that isn't in use to the slots. Asking for numbers that have no
// controller is also what makes Wine look for new ones.
void Scan() {
    for (int real = 0; real < JoystickSlots::kCount; ++real) {
        {
            Lock lock;
            if (!g_slots.AnyLost()) { return; }
            if (g_slots.InUse(real)) { continue; }
        }
        JOYINFOEX info = {};
        info.dwSize = sizeof(info);
        info.dwFlags = JOY_RETURNALL;
        JOYCAPSW caps;
        if (g_real_pos(UINT(real), &info) != JOYERR_NOERROR) { continue; }
        if (g_real_caps(UINT_PTR(real), &caps, sizeof(caps)) != JOYERR_NOERROR) { continue; }
        int game;
        {
            Lock lock;
            game = g_slots.Offer(real, ModelOf(caps));
        }
        if (game < 0) { continue; }
        Log("controllers: %d is back (system number %d, %04x:%04x)", game, real, caps.wMid, caps.wPid);
        InterlockedExchange(&g_back_news, 1);
    }
}

// Looking for controllers can take many milliseconds, so it happens here, and only while one is lost.
auto WINAPI ScanThread(void* /*unused*/) -> DWORD {
    const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    auto reload = ImportedFunction<decltype(&joyConfigChanged)>(GetModuleHandleW(L"winmm.dll"), "joyConfigChanged");
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        for (DWORD waited = 0;; waited += kScanMs) {
            Scan();
            {
                Lock lock;
                if (!g_slots.AnyLost()) { break; }
            }
            Sleep(kScanMs);
            // Windows doesn't notice a controller that comes back on another USB port without this.
            // It messages every window on the system, so do it less often if the controller stays away.
            if (!wine && reload != nullptr && waited % (waited < kOftenMs ? kReloadMs : kRarer * kReloadMs) == 0) {
                reload(0);
            }
        }
    }
}

// The game has two readers per controller. RDefaultInput keeps asking and recovers by itself.
// RDeviceImpl, which serves rebound buttons, gives up after one failed read. A load can also bring
// back its "gave up" state, so this looks at the object itself and not at what was done before.
void ReviveDevices() {
    const uintptr_t manager = *AsPointer<uint32_t*>(Rva(addr::kInputManagerPtr));
    if (manager == 0) { return; }
    const auto* entry = *AsPointer<uint32_t**>(manager + addr::kInputJoysticksOffset);
    const auto* end = *AsPointer<uint32_t**>(manager + addr::kInputJoysticksOffset + 4);
    for (; entry != end; ++entry) {
        if (*entry == 0) { continue; }
        const uintptr_t device = *AsPointer<uint32_t*>(*entry + 0xC);
        if (device == 0 || *AsPointer<uint8_t*>(device + addr::kJoystickHasCaps) != 0) { continue; }
        const uint32_t joystick_id = *AsPointer<uint32_t*>(device + addr::kJoystickId);
        if (joystick_id >= JoystickSlots::kCount) { continue; }
        {
            Lock lock;
            if (!g_slots.Revived(static_cast<int>(joystick_id))) { continue; }
        }
        *AsPointer<uint8_t*>(device + addr::kJoystickConnected) = 0;  // else it sees no change
        AsPointer<void(__fastcall*)(uintptr_t)>(Rva(addr::kJoystickRefresh))(device);
    }
}

}  // namespace

void ControllersInit() {
    InitializeCriticalSection(&g_lock);
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE thread = g_wake != nullptr ? CreateThread(nullptr, 0, ScanThread, nullptr, 0, nullptr) : nullptr;
    if (thread == nullptr) {
        Log("controllers: could not start, reconnecting won't work");
        return;
    }
    CloseHandle(thread);
    if (!PatchIat(addr::kIatJoyGetPosEx, &PosHook, &g_real_pos) ||
        !PatchIat(addr::kIatJoyGetDevCapsW, &CapsHook, &g_real_caps)) {
        Log("controllers: could not install the hooks");
    }
}

void ControllersUpdate() {
    ReviveDevices();
    if (InterlockedExchange(&g_lost_news, 0)) { Notify("Controller disconnected."); }
    if (InterlockedExchange(&g_back_news, 0)) { Notify("Controller connected again."); }
}

}  // namespace bsr

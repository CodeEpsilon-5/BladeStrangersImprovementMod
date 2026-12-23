#include "controllers.h"

#include <windows.h>
#include <mmsystem.h>

#include "addresses.h"
#include "iat.h"
#include "joystick_slots.h"
#include "log.h"
#include "menu.h"

namespace bsr {
namespace {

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

JoystickSlots::Model ModelOf(const JOYCAPSW& c) { return MAKELONG(c.wMid, c.wPid); }

// The system number to read for a game number, or -1 while that controller is lost.
int RealFor(UINT_PTR game) {
    Lock l;
    return g_slots.Lost(static_cast<int>(game)) ? -1 : g_slots.Real(static_cast<int>(game));
}

MMRESULT WINAPI PosHook(UINT id, LPJOYINFOEX info) {
    if (id >= JoystickSlots::kCount) return g_real_pos(id, info);
    const int real = RealFor(id);
    if (real < 0) return JOYERR_UNPLUGGED;
    const MMRESULT r = g_real_pos(real, info);
    bool lost;
    {
        Lock l;
        lost = g_slots.OnRead(id, r == JOYERR_NOERROR);
    }
    if (lost) {
        Log("controllers: %u lost (system number %d, error %u)", id, real, r);
        InterlockedExchange(&g_lost_news, 1);
        SetEvent(g_wake);
    }
    return r;
}

MMRESULT WINAPI CapsHook(UINT_PTR id, LPJOYCAPSW caps, UINT size) {
    if (id >= JoystickSlots::kCount) return g_real_caps(id, caps, size);
    const int real = RealFor(id);
    if (real < 0) return JOYERR_UNPLUGGED;
    const MMRESULT r = g_real_caps(real, caps, size);
    if (r == JOYERR_NOERROR) {
        Lock l;
        g_slots.SetModel(static_cast<int>(id), ModelOf(*caps));
    }
    return r;
}

// Offers every controller that isn't in use to the slots. Asking for numbers that have no
// controller is also what makes Wine look for new ones.
void Scan() {
    for (int real = 0; real < JoystickSlots::kCount; ++real) {
        {
            Lock l;
            if (!g_slots.AnyLost()) return;
            if (g_slots.InUse(real)) continue;
        }
        JOYINFOEX info = {};
        info.dwSize = sizeof(info);
        info.dwFlags = JOY_RETURNALL;
        JOYCAPSW caps;
        if (g_real_pos(real, &info) != JOYERR_NOERROR) continue;
        if (g_real_caps(real, &caps, sizeof(caps)) != JOYERR_NOERROR) continue;
        int game;
        {
            Lock l;
            game = g_slots.Offer(real, ModelOf(caps));
        }
        if (game < 0) continue;
        Log("controllers: %d is back (system number %d, %04x:%04x)", game, real, caps.wMid, caps.wPid);
        InterlockedExchange(&g_back_news, 1);
    }
}

// Looking for controllers can take many milliseconds, so it happens here, and only while one is lost.
DWORD WINAPI ScanThread(void*) {
    const bool wine = GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_get_version") != nullptr;
    auto reload = reinterpret_cast<decltype(&joyConfigChanged)>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"winmm.dll"), "joyConfigChanged")));
    for (;;) {
        WaitForSingleObject(g_wake, INFINITE);
        for (DWORD waited = 0;; waited += kScanMs) {
            Scan();
            {
                Lock l;
                if (!g_slots.AnyLost()) break;
            }
            Sleep(kScanMs);
            // Windows doesn't notice a controller that comes back on another USB port without this.
            // It messages every window on the system, so do it less often if the controller stays away.
            if (!wine && reload && waited % (waited < 60000 ? kReloadMs : 5 * kReloadMs) == 0) reload(0);
        }
    }
}

// The game has two readers per controller. RDefaultInput keeps asking and recovers by itself.
// RDeviceImpl, which serves rebound buttons, gives up after one failed read. A load can also bring
// back its "gave up" state, so this looks at the object itself and not at what was done before.
void ReviveDevices() {
    const uintptr_t manager = *reinterpret_cast<uint32_t*>(Rva(addr::kInputManagerPtr));
    if (!manager) return;
    const auto* it = *reinterpret_cast<uint32_t**>(manager + addr::kInputJoysticksOffset);
    const auto* end = *reinterpret_cast<uint32_t**>(manager + addr::kInputJoysticksOffset + 4);
    for (; it != end; ++it) {
        if (!*it) continue;
        const uintptr_t device = *reinterpret_cast<uint32_t*>(*it + 0xC);
        if (!device || *reinterpret_cast<uint8_t*>(device + addr::kJoystickHasCaps)) continue;
        const uint32_t id = *reinterpret_cast<uint32_t*>(device + addr::kJoystickId);
        if (id >= JoystickSlots::kCount) continue;
        {
            Lock l;
            if (!g_slots.Revived(static_cast<int>(id))) continue;
        }
        *reinterpret_cast<uint8_t*>(device + addr::kJoystickConnected) = 0;  // else it sees no change
        reinterpret_cast<void(__fastcall*)(uintptr_t)>(Rva(addr::kJoystickRefresh))(device);
    }
}

}  // namespace

void ControllersInit() {
    InitializeCriticalSection(&g_lock);
    g_wake = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    HANDLE t = g_wake ? CreateThread(nullptr, 0, ScanThread, nullptr, 0, nullptr) : nullptr;
    if (!t) {
        Log("controllers: could not start, reconnecting won't work");
        return;
    }
    CloseHandle(t);
    if (!PatchIat(addr::kIatJoyGetPosEx, &PosHook, &g_real_pos) ||
        !PatchIat(addr::kIatJoyGetDevCapsW, &CapsHook, &g_real_caps))
        Log("controllers: could not install the hooks");
}

void ControllersUpdate() {
    ReviveDevices();
    if (InterlockedExchange(&g_lost_news, 0)) Notify("Controller disconnected.");
    if (InterlockedExchange(&g_back_news, 0)) Notify("Controller connected again.");
}

}  // namespace bsr

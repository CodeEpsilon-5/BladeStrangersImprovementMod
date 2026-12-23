// Blade Strangers Improvement Mod (BSIM), for the Steam version (32-bit).
// Copyright (C) 2026 CodeEpsilon-5. GNU General Public License version 3, see LICENSE.
// Loads the real winmm.dll, waits until the game code is ready and starts the parts of the mod. The
// rollback is in a DLL of its own: see extensions.h.
#include <windows.h>

#include <MinHook.h>

#include <cstdlib>
#include <cstring>
#include <iterator>

#include "addresses.h"
#include "log.h"
#include "controllers.h"
#include "crash.h"
#include "dll_hash.h"
#include "early_start.h"
#include "extensions.h"
#include "freeze.h"
#include "game_tick.h"
#include "iat.h"
#include "late_messages.h"
#include "loader_version.h"
#include "menu.h"
#include "pointer.h"
#include "rematch.h"
#include "settings.h"
#if BSR_TESTS
#include "input_log.h"
#include "probe.h"
#endif

auto LoadRealWinmm() -> bool;  // src/loader/proxy/winmm_proxy.cpp

namespace bsr {
namespace {

constexpr wchar_t kIniName[] = L"bsrollback.ini";
wchar_t g_ini[MAX_PATH + std::size(kIniName)];  // room for the longest folder and the file name

void FindIni() {
    GetModuleFileNameW(nullptr, g_ini, MAX_PATH);
    wchar_t* slash = wcsrchr(g_ini, L'\\');
    if (slash) *(slash + 1) = 0;
    lstrcatW(g_ini, kIniName);
}

auto IniInt(const wchar_t* section, const wchar_t* key, int def) -> int {
    return static_cast<int>(GetPrivateProfileIntW(section, key, def, g_ini));
}

auto GameCodeReady() -> bool {
    return std::memcmp(AsPointer<const void*>(Rva(addr::kOriginalEntry)), addr::kOriginalEntryBytes,
                       sizeof(addr::kOriginalEntryBytes)) == 0;
}

#if BSR_TESTS
void LogRng(const char* label, uint32_t rva) {
    const auto* state = AsPointer<const uint32_t*>(Rva(rva));
    Log("  %s state: %08x %08x %08x %08x", label, state[1], state[2], state[3], state[4]);
}

// Reads [probes] from the ini: name=0xRVA. Falls back to the built-in list.
void InstallProbes() {
    static char names[kMaxProbes][64];
    wchar_t keys[4096];
    DWORD len = GetPrivateProfileStringW(L"probes", nullptr, L"", keys, 4096, g_ini);
    int added = 0;
    for (wchar_t* k = keys; len && *k && added < kMaxProbes; k += lstrlenW(k) + 1) {
        wchar_t val[64];
        GetPrivateProfileStringW(L"probes", k, L"", val, 64, g_ini);
        uint32_t rva = wcstoul(val, nullptr, 0);
        if (!rva) continue;
        WideCharToMultiByte(CP_UTF8, 0, k, -1, names[added], 64, nullptr, nullptr);
        if (ProbeAdd(names[added], rva)) ++added;
    }
    if (added == 0) {
        Log("no [probes] in bsrollback.ini, using the built-in list");
        ProbeAdd("rng_next", addr::kRngNext);
        ProbeAdd("swap_buffers", addr::kSwapBuffersFn);
        ProbeAdd("keyboard_poll", addr::kKeyboardPollFn);
        ProbeAdd("joy_poll_a", addr::kJoyPollFnA);
        ProbeAdd("joy_poll_b", addr::kJoyPollFnB);
    }
}

#endif

// The menu. Installed before the other hooks on the same imports, so it runs inside them:
// drawing time is measured without the menu, and the hotkeys see what the game sees.
decltype(&SwapBuffers) g_real_swap = nullptr;
auto WINAPI SwapHook(HDC device_context) -> BOOL {
    FreezeFrame();
    ControllersUpdate();
    MenuDraw(device_context);
    return g_real_swap(device_context);
}
decltype(&GetKeyboardState) g_real_keyboard = nullptr;
auto WINAPI KeyboardHook(PBYTE keys) -> BOOL {
    BOOL success = g_real_keyboard(keys);
    if (success && keys) MenuFilterKeyboard(keys);
    return success;
}
void InstallMenu() {
    SettingsLoad(g_ini);
    if (!PatchIat(addr::kIatSwapBuffers, &SwapHook, &g_real_swap) ||
        !PatchIat(addr::kIatGetKeyboardState, &KeyboardHook, &g_real_keyboard))
        Log("menu: could not install the hooks");
}

// Wine or real Windows, for reading other people's logs.
void LogSystem() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto wine = reinterpret_cast<const char*(__cdecl*)()>(reinterpret_cast<void*>(GetProcAddress(ntdll, "wine_get_version")));
    SYSTEM_INFO info;
    GetNativeSystemInfo(&info);
    Log("system: %s%s, %lu processors", wine ? "Wine " : "Windows", wine ? wine() : "", info.dwNumberOfProcessors);
}

volatile LONG g_init_started = 0;
HMODULE g_winmm = nullptr;  // this DLL

void InitOnce(const char* when) {
    if (InterlockedExchange(&g_init_started, 1)) return;
    FindIni();
    LogInit(IniInt(L"general", L"console", 0) != 0);
    Log("Blade Strangers Improvement Mod %s%s loaded, extension interface %u. game.exe base %#x, hooks installed %s", kLoaderVersion,
        BSR_TESTS ? " (test build)" : "", kBsimInterface, (unsigned)GameBase(), when);
    LogDllHash(g_winmm, "winmm.dll");
    LogSystem();
    CrashLogInit();
    if (MH_STATUS status = MH_Initialize(); status != MH_OK) {
        Log("MinHook init failed: %s", MH_StatusToString(status));
        return;
    }
#if BSR_TESTS
    ProbeInit();
    InstallProbes();
#endif
    ControllersInit();  // before the menu, whose hook calls ControllersUpdate
    InstallMenu();
    if (!RematchInit()) Log("no rematches after online matches");
    FreezeInit(true);
    LateMessagesInit();
#if BSR_TESTS
    if (IniInt(L"general", L"log_input", 0)) InputLogInit();
#endif
    if (IniInt(L"general", L"state", 1) == 0) {
        ExtensionsOff("it is switched off in bsrollback.ini");
    } else if (!GameTickInit()) {
        ExtensionsOff("the game's tick could not be hooked");
    } else {
        ExtensionsLoad(g_ini);
    }
}

// SteamStub decrypts .text after our DllMain has already run, so hooking there would patch
// encrypted bytes. The moment before the engine allocates its heaps is early enough, and by
// then the code is decrypted. (The game's security cookie setup would be earlier still, but
// it makes no import call when the loader has already set the cookie, as Wine does.)
void BeforeHeaps() {
    if (GameCodeReady()) InitOnce("before the game started");
}

auto WINAPI InitThread(void*) -> DWORD {
    // Safety net in case the hook above never runs.
    for (int waited = 0; !g_init_started; waited += 10) {
        if (GameCodeReady()) {
            for (int i = 0; i < 1000 && !g_init_started; ++i) Sleep(10);
            InitOnce("late: saves will be slow");
            break;
        }
        if (waited > 30000) return 0;  // not the game.exe we know
        Sleep(10);
    }
#if BSR_TESTS
    Sleep(1000);  // the log and the ini path are set up by now

    const int interval = IniInt(L"general", L"report_ms", 1000);
    for (;;) {
        Sleep(interval);
        if (IniInt(L"general", L"report", 1) == 0 && !(GetAsyncKeyState(VK_F9) & 1)) continue;
        Log("---- report ----");
        ProbeReport();
        LogRng("rng A", addr::kRngA);
        LogRng("rng B", addr::kRngB);
    }
#else
    return 0;
#endif
}

}  // namespace
}  // namespace bsr

auto WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID) -> BOOL {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        bsr::g_winmm = inst;
        if (!LoadRealWinmm()) return FALSE;
        // Loader lock is held here: do the real work later.
        bsr::EarlyStartInit(&bsr::BeforeHeaps);
        HANDLE thread = CreateThread(nullptr, 0, bsr::InitThread, nullptr, 0, nullptr);
        if (thread) CloseHandle(thread);
    }
    return TRUE;
}

// Blade Strangers Improvement Mod (BSIM), for the Steam version (32-bit).
// Copyright (C) 2026 CodeEpsilon-5. GNU General Public License version 3, see LICENSE.
// Loads the real winmm.dll, waits until the game code is ready and starts the parts of the mod. The
// rollback is in a DLL of its own: see extensions.h.
#include <windows.h>

#include <MinHook.h>

#include <array>
#include <cstdlib>
#include <cstring>
#include <string>

#include "addresses.h"
#include "import.h"
#include "log.h"
#include "controllers.h"
#include "crash.h"
#include "dll_hash.h"
#include "early_start.h"
#include "extensions.h"
#include "frame_times.h"
#include "freeze.h"
#include "game_tick.h"
#include "iat.h"
#include "late_messages.h"
#include "load_check.h"
#include "loader_version.h"
#include "menu.h"
#include "pointer.h"
#include "rematch.h"
#include "settings.h"
#include "update_check.h"
#if BSR_TESTS
#include "input_log.h"
#include "probe.h"
#endif

auto LoadRealWinmm() -> bool;  // src/loader/proxy/winmm_proxy.cpp

namespace bsr {
namespace {

constexpr DWORD kStartPollMs = 10, kStartWaitMs = 30000;  // for the code of the game to be decrypted
constexpr int kHookPolls = 1000;                          // then this many more for the hook to run
#if BSR_TESTS
constexpr size_t kNameSize = 64, kKeysSize = 4096;
constexpr DWORD kReportDelayMs = 1000;
#endif

constexpr auto kIniName = std::to_array(L"bsrollback.ini");
std::array<wchar_t, MAX_PATH + kIniName.size()> g_ini;  // room for the longest folder and the file name

void FindIni() {
    GetModuleFileNameW(nullptr, g_ini.data(), MAX_PATH);
    wchar_t* slash = wcsrchr(g_ini.data(), L'\\');
    if (slash != nullptr) { *(slash + 1) = 0; }
    lstrcatW(g_ini.data(), kIniName.data());
}

auto IniInt(const wchar_t* section, const wchar_t* key, int def) -> int {
    return static_cast<int>(GetPrivateProfileIntW(section, key, def, g_ini.data()));
}

auto GameCodeReady() -> bool {
    return std::memcmp(AsPointer<const void*>(Rva(addr::kOriginalEntry)), addr::kOriginalEntryBytes.data(),
                       sizeof(addr::kOriginalEntryBytes)) == 0;
}

#if BSR_TESTS
void LogRng(const char* label, uint32_t rva) {
    const auto* state = AsPointer<const uint32_t*>(Rva(rva));
    Log("  %s state: %08x %08x %08x %08x", label, state[1], state[2], state[3], state[4]);
}

// Reads [probes] from the ini: name=0xRVA. Falls back to the built-in list.
void InstallProbes() {
    static std::array<std::array<char, kNameSize>, kMaxProbes> names;
    std::array<wchar_t, kKeysSize> keys;
    DWORD len = GetPrivateProfileStringW(L"probes", nullptr, L"", keys.data(), keys.size(), g_ini.data());
    size_t added = 0;
    for (wchar_t* k = keys.data(); len != 0 && *k != 0 && added < kMaxProbes; k += lstrlenW(k) + 1) {
        std::array<wchar_t, kNameSize> val;
        GetPrivateProfileStringW(L"probes", k, L"", val.data(), val.size(), g_ini.data());
        uint32_t rva = wcstoul(val.data(), nullptr, 0);
        if (rva == 0) { continue; }
        WideCharToMultiByte(CP_UTF8, 0, k, -1, names[added].data(), kNameSize, nullptr, nullptr);
        if (ProbeAdd(names[added].data(), rva)) { ++added; }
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
    FrameTimesDrawn();
    FreezeFrame();
    ControllersUpdate();
    MenuDraw(device_context);
    return FrameTimesShow(g_real_swap, device_context);
}
decltype(&GetKeyboardState) g_real_keyboard = nullptr;
auto WINAPI KeyboardHook(PBYTE keys) -> BOOL {
    BOOL success = g_real_keyboard(keys);
    if (success != 0 && keys != nullptr) { MenuFilterKeyboard(std::span<BYTE, kKeyCount>(keys, kKeyCount)); }
    return success;
}
void InstallMenu() {
    SettingsLoad(g_ini.data());
    if (!PatchIat(addr::kIatSwapBuffers, &SwapHook, &g_real_swap) ||
        !PatchIat(addr::kIatGetKeyboardState, &KeyboardHook, &g_real_keyboard)) {
        Log("menu: could not install the hooks");
    }
}

// Wine or real Windows, for reading other people's logs.
void LogSystem() {
    HMODULE ntdll = GetModuleHandleW(L"ntdll.dll");
    const auto wine = ImportedFunction<const char*(__cdecl*)()>(ntdll, "wine_get_version");
    SYSTEM_INFO info;
    GetNativeSystemInfo(&info);
    Log("system: %s%s, %lu processors", wine != nullptr ? "Wine " : "Windows", wine != nullptr ? wine() : "",
        info.dwNumberOfProcessors);
}

// Antivirus programs sometimes take the rollback away. In the game this is easy to miss, so say it before the
// game has a window, and wait until the player has read it.
void WarnAboutRollback() {
    const RollbackState state = CurrentRollbackState();
    if (state != RollbackState::kMissing && state != RollbackState::kBlocked) {
        return;
    }
    std::wstring text = state == RollbackState::kMissing
                            ? L"The rollback is missing: there is no bsim_rollback.dll in the bsim\\extensions folder."
                            : L"The rollback can't be loaded: Windows can't use bsim_rollback.dll in the bsim\\extensions folder.";
    text += L"\n\nThe game still works, but online matches use its own netcode.\n\n"
            L"An antivirus program, such as Windows Defender, may have removed or blocked the file. Windows Security lists "
            L"what it did under \"Protection history\". Otherwise, install the mod again, with the whole bsim folder.\n\n"
            L"To play without rollback and without this message, set state=0 under [general] in bsrollback.ini.";
    MessageBoxW(nullptr, text.c_str(), L"Blade Strangers Improvement Mod", MB_OK | MB_ICONWARNING | MB_SETFOREGROUND | MB_TOPMOST);
}

volatile LONG g_init_started = 0;
HMODULE g_winmm = nullptr;  // this DLL

void InitOnce(const char* when) {
    if (InterlockedExchange(&g_init_started, 1)) { return; }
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
    FrameTimesInit();
    if (!RematchInit()) { Log("no rematches after online matches"); }
    FreezeInit(true);
    LateMessagesInit();
    LoadCheckInit();
#if BSR_TESTS
    if (IniInt(L"general", L"log_input", 0) != 0) { InputLogInit(); }
#endif
    if (!GameTickInit()) {
        ExtensionsOff("the game's tick could not be hooked");
        return;
    }
    const bool with_rollback = IniInt(L"general", L"state", 1) != 0;
    if (!with_rollback) {
        Log("rollback: switched off in bsrollback.ini");
    }
    ExtensionsLoad(g_ini.data(), with_rollback);
    if (g_settings.check_updates) { UpdateCheckStart(); }
    WarnAboutRollback();
}

// SteamStub decrypts .text after our DllMain has already run, so hooking there would patch
// encrypted bytes. The moment before the engine allocates its heaps is early enough, and by
// then the code is decrypted. (The game's security cookie setup would be earlier still, but
// it makes no import call when the loader has already set the cookie, as Wine does.)
void BeforeHeaps() {
    if (GameCodeReady()) { InitOnce("before the game started"); }
}

auto WINAPI InitThread(void* /*unused*/) -> DWORD {
    // Safety net in case the hook above never runs.
    for (DWORD waited = 0; g_init_started == 0; waited += kStartPollMs) {
        if (GameCodeReady()) {
            for (int i = 0; i < kHookPolls && g_init_started == 0; ++i) { Sleep(kStartPollMs); }
            InitOnce("late: saves will be slow");
            break;
        }
        if (waited > kStartWaitMs) {
            return 0;  // not the game.exe we know
        }
        Sleep(kStartPollMs);
    }
#if BSR_TESTS
    Sleep(kReportDelayMs);  // the log and the ini path are set up by now

    const int interval = IniInt(L"general", L"report_ms", 1000);
    for (;;) {
        Sleep(DWORD(interval));
        if (IniInt(L"general", L"report", 1) == 0 && (GetAsyncKeyState(VK_F9) & 1) == 0) { continue; }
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

auto WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID /*unused*/) -> BOOL {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        bsr::g_winmm = inst;
        if (!LoadRealWinmm()) { return FALSE; }
        // Loader lock is held here: do the real work later.
        bsr::EarlyStartInit(&bsr::BeforeHeaps);
        HANDLE thread = CreateThread(nullptr, 0, bsr::InitThread, nullptr, 0, nullptr);
        if (thread != nullptr) { CloseHandle(thread); }
    }
    return TRUE;
}

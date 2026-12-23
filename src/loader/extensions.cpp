#include "extensions.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <string>
#include <vector>

#include "dll_hash.h"
#include "hook.h"
#include "loader_version.h"
#include "lobby.h"
#include "log.h"
#include "settings.h"

namespace bsr {
namespace {

BsimExtension g_rollback = {};  // our copy: zeros where the extension's struct is shorter
std::vector<int32_t> g_values;  // of its settings
std::atomic<RollbackState> g_state = RollbackState::kNotYet;

auto __cdecl Hook(uint32_t rva, void* detour, void** original, const char* what) -> int32_t {
    return HookAddress(rva, detour, original, what) ? 1 : 0;
}

auto __cdecl FindPeer(uint64_t steam_id, const char* extension, BsimPeer* peer) -> int32_t {
    for (const LobbyPlayer& player : CurrentLobby().players) {
        if (player.self || player.id != steam_id) {
            continue;
        }
        const ExtensionEntry* entry = player.mod.Find(extension);
        if (entry == nullptr) {
            return 0;
        }
        *peer = {.network_version = entry->network_version, .working = entry->working ? 1 : 0};
        return 1;
    }
    return 0;
}

auto __cdecl LobbySize() -> uint32_t { return static_cast<uint32_t>(CurrentLobby().players.size()); }

BsimCore g_core = {.size = sizeof(BsimCore),
                   .loader_version = kLoaderVersion,
                   .ini_path = nullptr,
                   .log = &LogLine,
                   .hook = &Hook,
                   .find_peer = &FindPeer,
                   .lobby_size = &LobbySize,
};

template <typename Function>
auto Export(HMODULE dll, const char* name) -> Function {
    // By way of void(), the one function type that GCC lets you cast to anything.
    return reinterpret_cast<Function>(reinterpret_cast<void (*)()>(GetProcAddress(dll, name)));
}

auto GameFolder() -> std::wstring {
    std::array<wchar_t, MAX_PATH> path = {};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), MAX_PATH);
    const std::wstring file(path.data(), length);
    return file.substr(0, file.rfind(L'\\') + 1);
}

auto IsText(const char* text) -> bool { return text != nullptr && *text != '\0'; }

void LoadSettings() {
    g_values.clear();
    for (uint32_t i = 0; i < g_rollback.setting_count; ++i) {
        const BsimSetting& setting = g_rollback.settings[i];
        g_values.push_back(IniRead(g_rollback.section, setting.key, setting.standard, setting.lowest, setting.highest));
        setting.set(g_values.back());
    }
}

auto LoadRollback() -> RollbackState {
    const std::wstring path = GameFolder() + L"bsim\\bsim_rollback.dll";
    if (GetFileAttributesW(path.c_str()) == INVALID_FILE_ATTRIBUTES) {
        Log("extensions: bsim\\bsim_rollback.dll is missing");
        return RollbackState::kMissing;
    }
    HMODULE dll = LoadLibraryW(path.c_str());
    if (dll == nullptr) {
        Log("extensions: bsim\\bsim_rollback.dll could not be loaded (error %lu)", GetLastError());
        return RollbackState::kFailed;
    }
    LogDllHash(dll, "bsim_rollback.dll");
    const auto interface_of = Export<BsimInterfaceFunction>(dll, "BsimInterface");
    const auto load = Export<BsimLoadFunction>(dll, "BsimLoad");
    if (interface_of == nullptr || load == nullptr) {
        Log("extensions: bsim\\bsim_rollback.dll isn't an extension of this mod");
        return RollbackState::kFailed;
    }
    // Before anything else: with another number, everything but this function may be different.
    if (const uint32_t made_for = interface_of(); made_for != kBsimInterface) {
        Log("extensions: bsim\\bsim_rollback.dll was made for interface %u, but this winmm.dll has %u", made_for, kBsimInterface);
        return made_for < kBsimInterface ? RollbackState::kTooOld : RollbackState::kTooNew;
    }
    const BsimExtension* extension = load(&g_core);
    if (extension == nullptr) {
        Log("extensions: bsim\\bsim_rollback.dll didn't start");
        return RollbackState::kFailed;
    }
    std::memcpy(&g_rollback, extension, std::min<size_t>(extension->size, sizeof(g_rollback)));
    if (!IsText(g_rollback.id) || !IsText(g_rollback.version) || std::strcmp(g_rollback.id, kRollbackId) != 0 ||
        g_rollback.gameplay != BsimGameplay::kUnchanged) {
        Log("extensions: bsim\\bsim_rollback.dll doesn't say what it is");
        return RollbackState::kFailed;
    }
    Log("extensions: rollback %s, network version %d, %s", g_rollback.version, g_rollback.network_version,
        g_rollback.working != 0 ? "works" : "COULD NOT START");
    if (g_rollback.working == 0) {
        return RollbackState::kFailed;
    }
    LoadSettings();
    return RollbackState::kWorking;
}

}  // namespace

void ExtensionsLoad(const wchar_t* ini) {
    g_core.ini_path = ini;
    g_state = LoadRollback();
    if (g_state != RollbackState::kWorking) {
        Log("ROLLBACK IS NOT AVAILABLE: online matches use the game's own netcode");
    }
}

void ExtensionsOff(const char* why) {
    Log("ROLLBACK IS NOT AVAILABLE: %s. Online matches use the game's own netcode", why);
    g_state = RollbackState::kOff;
}

auto CurrentRollbackState() -> RollbackState { return g_state; }

auto WhyNoRollback() -> const char* {
    switch (g_state.load()) {
        case RollbackState::kNotYet:
        case RollbackState::kWorking: return nullptr;
        case RollbackState::kOff: return "Rollback is off, so online matches use the game's own netcode.";
        case RollbackState::kMissing:
            return "bsim_rollback.dll is missing from the bsim folder, so online matches use the game's own netcode.";
        case RollbackState::kTooOld:
            return "bsim_rollback.dll is too old for this winmm.dll, so online matches use the game's own netcode. "
                   "Please install the newest version of both.";
        case RollbackState::kTooNew:
            return "winmm.dll is too old for this bsim_rollback.dll, so online matches use the game's own netcode. "
                   "Please install the newest version of both.";
        case RollbackState::kFailed: break;
    }
    return "Rollback couldn't start on this PC, so online matches use the game's own netcode. "
           "Please send bsrollback.log to the mod's author.";
}

auto Rollback() -> const BsimExtension* { return g_state == RollbackState::kWorking ? &g_rollback : nullptr; }

auto ExtensionSetting(uint32_t index) -> int32_t { return g_values[index]; }

void ChangeExtensionSetting(uint32_t index, int32_t value) {
    g_values[index] = value;
    g_rollback.settings[index].set(value);
}

void SaveExtensionSettings() {
    for (uint32_t i = 0; i < g_values.size(); ++i) {
        IniWrite(g_rollback.section, g_rollback.settings[i].key, g_values[i]);
    }
}

auto CurrentConnection() -> std::optional<BsimConnection> {
    const BsimExtension* rollback = Rollback();
    BsimConnection connection = {};
    if (rollback == nullptr || rollback->connection == nullptr || rollback->connection(&connection) == 0) {
        return {};
    }
    return connection;
}

void DescribeSavedMemory(const char* label, uint32_t address) {
    const BsimExtension* rollback = Rollback();
    if (rollback != nullptr && rollback->describe_memory != nullptr) {
        rollback->describe_memory(label, address);
    }
}

}  // namespace bsr

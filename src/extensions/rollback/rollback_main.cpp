// bsim_rollback.dll: rollback netcode, as an extension of winmm.dll. See bsim_extension.h for the link.
#include <windows.h>

#include <array>

#include "log.h"
#include "online_round.h"
#include "rollback_link.h"
#include "rollback_settings.h"
#include "rollback_version.h"
#include "state.h"
#include "watched_memory.h"

namespace bsr {

RollbackSettings g_rollback_settings;

namespace {

constexpr auto kSettings = std::to_array<BsimSetting>({
    {.key = "rollback_enabled",
     .label = "Use rollback online",
     .note = "Applies from the next round.",
     .format = nullptr,
     .lowest = 0,
     .highest = 1,
     .standard = 1,
     .set = [](int32_t value) -> void { g_rollback_settings.enabled = value != 0; },
    },
    {.key = "input_delay",
     .label = "Input delay",
     .note = "Applies right away. Only affects your side.",
     .format = "%d frames",
     .lowest = 0,
     .highest = RollbackSettings::kMaxInputDelay,
     .standard = 2,
     .set = [](int32_t value) -> void { g_rollback_settings.input_delay = value; },
    },
    {.key = "max_rollback",
     .label = "Rollback limit",
     .note = "Applies from the next round.",
     .format = "%d frames",
     .lowest = 1,
     .highest = RollbackSettings::kMaxRollback,
     .standard = RollbackSettings::kMaxRollback,
     .set = [](int32_t value) -> void { g_rollback_settings.max_rollback = value; },
    },
});

auto __cdecl Connection(BsimConnection* connection) -> int32_t {
    const auto round = CurrentRoundStatus();
    if (!round) {
        return 0;
    }
    *connection = {
        .ping_ms = round->ping_ms,
        .rollback_ticks = round->rollback,
    };
    return 1;
}

BsimExtension g_extension = {};

}  // namespace
}  // namespace bsr

extern "C" __declspec(dllexport) constexpr BsimDeclaration BsimExtensionDeclaration = {
    .size = sizeof(BsimDeclaration),
    .interface_version = kBsimInterface,
    .network_version = bsr::kProtocol,
    .gameplay = BsimGameplay::kUnchanged,
    .switching = BsimSwitching::kRestart,  // it has to see the game make its heaps
    .id = BsimText<kBsimIdSize>("rollback"),
    .version = BsimText<kBsimVersionSize>(bsr::kRollbackVersion),
};

extern "C" __declspec(dllexport) auto __cdecl BsimLoad(const BsimCore* core) -> const BsimExtension* {
    using namespace bsr;
    g_core = core;
    Log("rollback: version %s%s, network version %d", kRollbackVersion, BSR_TESTS ? " (test build)" : "", kProtocol);
    if (!WatchedMemoryInit()) {
        Log("memory: could not hook the big heaps, saves will be slow");
    }
    BsimExtension& extension = g_extension;
    extension.size = sizeof(extension);
    extension.working = StateInit(core->ini_path) ? 1 : 0;
    extension.tab = "Netplay";
    extension.settings = kSettings.data();
    extension.setting_count = kSettings.size();
    extension.around_tick = &AroundTick;
    extension.connection = &Connection;
    extension.describe_memory = &LogDiffFromSave;
    extension.save_match = &SaveMatch;
    extension.load_match = &LoadMatch;
    extension.save_slot = &SaveSlot;
    extension.load_slot = &LoadSlot;
    return &extension;
}

auto WINAPI DllMain(HINSTANCE inst, DWORD reason, LPVOID /*reserved*/) -> BOOL {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);  // everything else happens in BsimLoad
    }
    return TRUE;
}

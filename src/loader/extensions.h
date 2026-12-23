#pragma once
#include <cstdint>
#include <optional>

#include "bsim_extension.h"

namespace bsr {

// Loads bsim\bsim_rollback.dll from the game's folder. Later also other extensions.
// Call it once, before the game makes its heaps, or saves will be slow.
void ExtensionsLoad(const wchar_t* ini);
void ExtensionsOff(const char* why);  // instead of that

enum class RollbackState : uint8_t {
    kNotYet,
    kWorking,
    kOff,       // switched off in the ini
    kMissing,   // no DLL
    kTooOld,    // the DLL was made for an older winmm.dll
    kTooNew,    // or for a newer one
    kFailed,    // it couldn't start; the log says why
};
auto CurrentRollbackState() -> RollbackState;
// Why online matches use the game's own netcode, for the player. Null if rollback works, or isn't started yet.
auto WhyNoRollback() -> const char*;

// The loaded rollback, or null unless it works. Any thread.
auto Rollback() -> const BsimExtension*;
constexpr const char* kRollbackId = "rollback";

// The settings of the rollback, in the order of its list. The game's thread only.
auto ExtensionSetting(uint32_t index) -> int32_t;
void ChangeExtensionSetting(uint32_t index, int32_t value);
void SaveExtensionSettings();

auto CurrentConnection() -> std::optional<BsimConnection>;
void DescribeSavedMemory(const char* label, uint32_t address);  // for the crash log

}  // namespace bsr

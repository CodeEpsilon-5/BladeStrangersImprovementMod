#pragma once
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "bsim_extension.h"

namespace bsr {

// Loads every valid extension in bsim\extensions: the rollback first, then the others in the order of their
// file names, so that it is the same every time. Call it once, before the game makes its heaps, or saves will
// be slow. Without `with_rollback`, it leaves the rollback out.
void ExtensionsLoad(const wchar_t* ini, bool with_rollback);
void ExtensionsOff(const char* why);  // instead of that

// ---- All extensions. The game's thread only.

struct ExtensionStatus {
    std::string file;
    std::string id, version;  // empty if the file doesn't say
    bool active;
    bool wanted;       // what the player chose
    bool has_switch;   // whether the player can choose at all
    std::string note;  // for the player: why it doesn't run, or what a switch waits for. May be empty
};
auto ExtensionCount() -> uint32_t;
auto StatusOf(uint32_t extension) -> ExtensionStatus;
// Saved at once. It happens before the next tick, after the online match, or at the next start.
void SwitchExtension(uint32_t extension, bool wanted);

// The ones that are on, or null.
auto ActiveExtension(uint32_t extension) -> const BsimExtension*;
auto ActiveDeclarations() -> std::vector<BsimDeclaration>;

// The settings of a loaded extension, in the order of its list.
struct SettingPlace {
    uint32_t extension;
    uint32_t setting;
};
auto ExtensionSetting(SettingPlace place) -> int32_t;
// The names for its numbers, from `lowest` to `highest`, or null if it is a checkbox or a slider.
auto ExtensionSettingNames(SettingPlace place) -> const char* const*;
void ChangeExtensionSetting(SettingPlace place, int32_t value);
void SaveExtensionSettings(uint32_t extension);

// Switches what the player asked for, then runs a tick through the extensions that are on.
void RunTickInExtensions(uintptr_t app, void (*game_tick)());

// ---- The rollback

enum class RollbackState : uint8_t {
    kNotYet,
    kWorking,
    kOff,      // switched off in the ini
    kMissing,  // no DLL
    kBlocked,  // the DLL is there, but Windows can't load it, or it is damaged
    kTooOld,   // the DLL was made for an older winmm.dll
    kTooNew,   // or for a newer one
    kFailed,   // it couldn't start; the log says why
};
auto CurrentRollbackState() -> RollbackState;
// Why online matches use the game's own netcode, for the player. Null if rollback works, or isn't started yet.
auto WhyNoRollback() -> const char*;

// What the rollback says about itself, or null unless it works. Any thread.
auto Rollback() -> const BsimDeclaration*;
constexpr const char* kRollbackId = "rollback";
constexpr uint32_t kRollbackIndex = 0;  // it is the first extension, if there is one

auto CurrentConnection() -> std::optional<BsimConnection>;
// For the crash log. Any thread.
void DescribeSavedMemory(const char* label, uint32_t address);

}  // namespace bsr

#include "extensions.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "dll_hash.h"
#include "extension_file.h"
#include "hook.h"
#include "loader_version.h"
#include "lobby.h"
#include "log.h"
#include "match_session.h"
#include "menu.h"
#include "settings.h"
#include "unhook.h"

namespace bsr {
namespace {

using extension_file::Text;

constexpr const wchar_t* kRollbackFile = L"bsim_rollback.dll";
constexpr const char* kSwitches = "extensions";  // section of the ini
constexpr size_t kMostExtensions = lobby_entry::kMostExtensions;
constexpr uint32_t kSlots = 8;  // for the saves of each extension, which reads this from BsimCore

// What the ini has for each id. An extension that crashes the game while it starts leaves kStarting behind,
// and is left out from then on, or the game couldn't start any more.
enum Switch : uint8_t { kSwitchedOff, kSwitchedOn, kStarting };

struct Extension {
    std::wstring path;
    std::string file;
    FileProblem problem = FileProblem::kNone;
    BsimDeclaration declaration = {};
    std::string why_not;  // it can't run at all, until the next start
    std::string failure;  // the last attempt to switch it didn't work
    bool wanted = false;
    bool active = false;

    HMODULE dll = nullptr;
    std::atomic<bool> loaded = false;  // the rest is only there then
    BsimExtension offers = {};         // our copy: zeros where the extension's struct is shorter
    std::string section;               // of its settings in the ini
    std::vector<int32_t> values;
    std::array<bool, kSlots> slot_saved = {};  // since we were last online

    [[nodiscard]] auto Id() const -> std::string { return std::string(Text(declaration.id)); }
    [[nodiscard]] auto Version() const -> std::string { return std::string(Text(declaration.version)); }
    [[nodiscard]] auto IsRollback() const -> bool { return Id() == kRollbackId; }
    [[nodiscard]] auto OfflineOnly() const -> bool { return declaration.gameplay == BsimGameplay::kOffline; }
    [[nodiscard]] auto Anytime() const -> bool { return declaration.switching == BsimSwitching::kAnytime; }
};
std::vector<std::unique_ptr<Extension>> g_extensions;  // only grows in ExtensionsLoad
std::atomic<bool> g_listed = false;  // g_extensions is complete
std::atomic<RollbackState> g_state = RollbackState::kNotYet;

// ---- What extensions can call

auto __cdecl Hook(uint32_t rva, void* detour, void** original, const char* what) -> int32_t {
    return HookAddress(rva, detour, original, what) ? 1 : 0;
}

auto __cdecl Unhook(uint32_t rva, void* detour) -> int32_t { return UnhookAddress(rva, detour) ? 1 : 0; }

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

// Offline ends when a lobby is entered, not when the match starts: from then on, others count on us to play
// the same game. Every online match comes from a lobby. The session is there in case Steam didn't tell us.
auto Online() -> bool { return InLobby() || OnlineSession(); }

bool g_may_save = false;    // between two ticks, in the `around_tick` of an extension
size_t g_caller = 0;         // that extension
bool g_match_saved = false;  // since we were last online

// Why the match can't be saved or loaded now, or kDone if it can.
auto SavingAllowed() -> BsimSaveResult {
    if (Online()) {
        return BsimSaveResult::kOnline;
    }
    if (Rollback() == nullptr) {
        return BsimSaveResult::kNoRollback;
    }
    const BsimExtension& rollback = g_extensions[kRollbackIndex]->offers;
    if (rollback.save_match == nullptr || rollback.load_match == nullptr) {
        return BsimSaveResult::kNoRollback;
    }
    return g_may_save ? BsimSaveResult::kDone : BsimSaveResult::kNotNow;
}

auto __cdecl SaveMatch() -> BsimSaveResult {
    BsimSaveResult result = SavingAllowed();
    if (result == BsimSaveResult::kDone) {
        result = g_extensions[kRollbackIndex]->offers.save_match();
    }
    g_match_saved = g_match_saved || result == BsimSaveResult::kDone;
    return result;
}

auto __cdecl LoadMatch() -> BsimSaveResult {
    const BsimSaveResult allowed = SavingAllowed();
    if (allowed != BsimSaveResult::kDone) {
        return allowed;
    }
    return g_match_saved ? g_extensions[kRollbackIndex]->offers.load_match() : BsimSaveResult::kNoSave;
}

// The same for the slots of the extension that asks.
auto SlotAllowed(uint32_t slot) -> BsimSaveResult {
    const BsimSaveResult allowed = SavingAllowed();
    if (allowed != BsimSaveResult::kDone) {
        return allowed;
    }
    const BsimExtension& rollback = g_extensions[kRollbackIndex]->offers;
    if (rollback.save_slot == nullptr || rollback.load_slot == nullptr) {
        return BsimSaveResult::kNoRollback;  // an older one
    }
    return slot < kSlots ? BsimSaveResult::kDone : BsimSaveResult::kNoSlot;
}

auto PlaceOf(uint32_t slot) -> uint32_t { return (static_cast<uint32_t>(g_caller) * kSlots) + slot; }

auto __cdecl SaveSlot(uint32_t slot) -> BsimSaveResult {
    const BsimSaveResult allowed = SlotAllowed(slot);
    if (allowed != BsimSaveResult::kDone) {
        return allowed;
    }
    const BsimSaveResult result = g_extensions[kRollbackIndex]->offers.save_slot(PlaceOf(slot));
    if (result == BsimSaveResult::kDone) {
        g_extensions[g_caller]->slot_saved.at(slot) = true;
    }
    return result;
}

auto __cdecl LoadSlot(uint32_t slot) -> BsimSaveResult {
    const BsimSaveResult allowed = SlotAllowed(slot);
    if (allowed != BsimSaveResult::kDone) {
        return allowed;
    }
    return g_extensions[g_caller]->slot_saved.at(slot) ? g_extensions[kRollbackIndex]->offers.load_slot(PlaceOf(slot))
                                                       : BsimSaveResult::kNoSave;
}

// Or a load could go back to before we were online.
void ForgetSavesOnline() {
    if (!Online()) {
        return;
    }
    g_match_saved = false;
    for (const auto& extension : g_extensions) {
        extension->slot_saved = {};
    }
}

BsimCore g_core = {.size = sizeof(BsimCore),
                   .loader_version = kLoaderVersion,
                   .ini_path = nullptr,
                   .log = &LogLine,
                   .hook = &Hook,
                   .unhook = &Unhook,
                   .find_peer = &FindPeer,
                   .lobby_size = &LobbySize,
                   .save_match = &SaveMatch,
                   .load_match = &LoadMatch,
                   .slot_count = kSlots,
                   .save_slot = &SaveSlot,
                   .load_slot = &LoadSlot,
};

// ---- Finding them

auto GameFolder() -> std::wstring {
    std::array<wchar_t, MAX_PATH> path = {};
    const DWORD length = GetModuleFileNameW(nullptr, path.data(), MAX_PATH);
    const std::wstring file(path.data(), length);
    return file.substr(0, file.rfind(L'\\') + 1);
}

auto Utf8(const std::wstring& text) -> std::string {
    const int length = static_cast<int>(text.size());
    std::string result(static_cast<size_t>(WideCharToMultiByte(CP_UTF8, 0, text.data(), length, nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), length, result.data(), static_cast<int>(result.size()), nullptr, nullptr);
    return result;
}

// The same on every system and in every language. File names on Windows don't tell the cases apart.
auto Lowercase(std::wstring name) -> std::wstring {
    for (wchar_t& letter : name) {
        if (letter >= L'A' && letter <= L'Z') {
            letter = static_cast<wchar_t>(letter - L'A' + L'a');
        }
    }
    return name;
}

// The DLLs in the folder, the rollback first, then by name.
auto DllsIn(const std::wstring& folder) -> std::vector<std::wstring> {
    std::vector<std::wstring> names;
    WIN32_FIND_DATAW found = {};
    HANDLE search = FindFirstFileW((folder + L"*").c_str(), &found);
    if (search == INVALID_HANDLE_VALUE) {
        return names;
    }
    do {
        const std::wstring name(static_cast<const wchar_t*>(found.cFileName));
        if ((found.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) == 0 && Lowercase(name).ends_with(L".dll")) {
            names.push_back(name);
        }
    } while (FindNextFileW(search, &found) != 0);
    FindClose(search);
    std::ranges::sort(names, [](const std::wstring& left, const std::wstring& right) -> bool {
        const std::wstring left_name = Lowercase(left);
        const std::wstring right_name = Lowercase(right);
        const bool left_later = left_name != kRollbackFile;
        const bool right_later = right_name != kRollbackFile;
        return left_later != right_later ? right_later : left_name < right_name;
    });
    return names;
}

auto WhyNot(FileProblem problem) -> const char* {
    switch (problem) {
        case FileProblem::kNone: return "";
        case FileProblem::kBlocked: return "Windows can't open or load this file. An antivirus program may be blocking it.";
        case FileProblem::kNotADll: return "This isn't a DLL, or it is damaged.";
        case FileProblem::kNot32Bit: return "This DLL isn't 32-bit, but the game is.";
        case FileProblem::kNotAnExtension: return "This DLL isn't an extension of this mod.";
        case FileProblem::kTooOld: return "This was made for an older version of the mod. Look for a newer one.";
        case FileProblem::kTooNew: return "This needs a newer version of the mod.";
        case FileProblem::kBadDeclaration: break;
    }
    return "This doesn't say correctly what it is.";
}

// Why a file that is an extension may still not run. Empty if it may.
auto WhyRefused(const Extension& extension, bool is_rollback_file) -> std::string {
    if (extension.IsRollback() != is_rollback_file) {
        return is_rollback_file ? "This isn't the rollback." : "Only bsim_rollback.dll can be the rollback.";
    }
    for (const auto& other : g_extensions) {
        if (other->why_not.empty() && other->declaration.id == extension.declaration.id) {
            return "This is the same extension as " + other->file + ". Only one of them can run.";
        }
    }
    if (extension.declaration.gameplay == BsimGameplay::kChanged) {
        return "This changes how fights play out. The mod can't keep such extensions out of matches with players who don't "
               "have them yet, so it doesn't load them.";
    }
    const auto valid = std::ranges::count_if(g_extensions, [](const auto& other) -> bool { return other->why_not.empty(); });
    if (std::cmp_greater_equal(valid, kMostExtensions)) {
        return "There are too many extensions.";
    }
    return {};
}

void AddFile(const std::wstring& folder, const std::wstring& name) {
    Extension found;
    std::vector<char> bytes = ReadDll((folder + name).c_str());
    const ExtensionFile file = bytes.empty() ? ExtensionFile{.problem = FileProblem::kBlocked} : ReadExtensionFile(bytes);
    const std::string display_name = Utf8(name);
    LogHash(bytes, display_name.c_str());

    std::string why_not = WhyNot(file.problem);
    found.problem = file.problem;
    if (file.problem == FileProblem::kNone) {
        found.declaration = file.declaration;
        why_not = WhyRefused(found, Lowercase(name) == kRollbackFile);
    }
    Extension& extension = *g_extensions.emplace_back(std::make_unique<Extension>());
    extension.path = folder + name;
    extension.file = display_name;
    extension.problem = file.problem;
    extension.declaration = found.declaration;
    extension.why_not = why_not;
    if (!why_not.empty()) {
        Log("extensions: %s is left out. %s", display_name.c_str(), why_not.c_str());
    }
}

// ---- Starting them

auto IsText(const char* text) -> bool { return text != nullptr && *text != '\0'; }

auto ValidSettings(const BsimExtension& offers) -> bool {
    if (offers.setting_count == 0) {
        return true;
    }
    return offers.settings != nullptr &&
           std::all_of(offers.settings, offers.settings + offers.setting_count, [](const BsimSetting& setting) -> bool {
               return IsText(setting.key) && IsText(setting.label) && setting.set != nullptr && setting.lowest <= setting.highest;
           });
}

// Whether the names fit the one setting that they are for.
auto ValidNames(const BsimChoices& choices, const BsimExtension& offers) -> bool {
    if (!IsText(choices.key) || choices.names == nullptr) {
        return false;
    }
    const std::string_view key = choices.key;
    const auto same_key = std::count_if(offers.choices, offers.choices + offers.choice_count, [key](const BsimChoices& one) -> bool {
        return IsText(one.key) && key == one.key;
    });
    const BsimSetting* const end = offers.settings + offers.setting_count;
    const BsimSetting* const setting =
        std::find_if(offers.settings, end, [key](const BsimSetting& one) -> bool { return key == one.key; });
    return same_key == 1 && setting != end &&
           int64_t{choices.name_count} == int64_t{setting->highest} - setting->lowest + 1 &&
           std::all_of(choices.names, choices.names + choices.name_count, &IsText);
}

auto ValidChoices(const BsimExtension& offers) -> bool {
    return offers.choice_count == 0 ||
           (offers.choices != nullptr &&
            std::all_of(offers.choices, offers.choices + offers.choice_count,
                        [&offers](const BsimChoices& choices) -> bool { return ValidNames(choices, offers); }));
}

auto ValidLists(const BsimExtension& offers) -> bool {
    return offers.list_count == 0 ||
           (offers.lists != nullptr && std::all_of(offers.lists, offers.lists + offers.list_count, [](const BsimList& list) -> bool {
                return IsText(list.label) && list.count != nullptr && list.name != nullptr && list.chosen != nullptr &&
                       list.choose != nullptr;
            }));
}

// Loads the DLL and starts it, or has it ready for `set_active`. Returns what went wrong, or null.
auto LoadDll(Extension& extension) -> const char* {
    // Or Windows may stop the game with a message box if the DLL needs another one that isn't there.
    DWORD error_mode = 0;
    SetThreadErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX, &error_mode);
    HMODULE dll = LoadLibraryW(extension.path.c_str());
    const DWORD error = GetLastError();
    SetThreadErrorMode(error_mode, nullptr);
    extension.dll = dll;
    if (dll == nullptr) {
        Log("extensions: %s could not be loaded (error %lu)", extension.file.c_str(), error);
        extension.problem = FileProblem::kBlocked;
        return WhyNot(extension.problem);
    }
    // By way of void(), the one function type that GCC lets you cast to anything.
    const auto load = reinterpret_cast<BsimLoadFunction>(reinterpret_cast<void (*)()>(GetProcAddress(dll, "BsimLoad")));
    const BsimExtension* offers = load != nullptr ? load(&g_core) : nullptr;
    if (offers == nullptr) {
        return "It could not start.";
    }
    std::memcpy(&extension.offers, offers, std::min<size_t>(offers->size, sizeof(extension.offers)));
    if (extension.offers.working == 0) {
        return "It could not start.";
    }
    if (extension.Anytime() != (extension.offers.set_active != nullptr) || !ValidSettings(extension.offers) ||
        !ValidChoices(extension.offers) || !ValidLists(extension.offers)) {
        return "It doesn't offer what it says, so it is left out.";
    }
    // The rollback had its settings here before there were other extensions.
    extension.section = extension.IsRollback() ? "netplay" : "extension." + extension.Id();
    for (uint32_t i = 0; i < extension.offers.setting_count; ++i) {
        const BsimSetting& setting = extension.offers.settings[i];
        extension.values.push_back(
            IniRead(extension.section.c_str(), setting.key, setting.standard, setting.lowest, setting.highest));
        setting.set(extension.values.back());
    }
    extension.loaded = true;
    return nullptr;
}

void SwitchOn(Extension& extension) {
    const std::string name = extension.Id();
    // Not again for one that has run already: offline-only ones come back after every lobby.
    const bool first_time = !extension.loaded && !extension.IsRollback();
    if (first_time) {
        IniWrite(kSwitches, name.c_str(), kStarting);
    }
    if (!extension.loaded) {
        Log("extensions: starting %s", extension.file.c_str());
        if (const char* problem = LoadDll(extension); problem != nullptr) {
            extension.why_not = problem;  // its code has run already, so don't try again
        }
    }
    if (extension.loaded) {
        extension.active = !extension.Anytime() || extension.offers.set_active(1) != 0;
        extension.failure = extension.active ? "" : "It could not be switched on.";
    }
    if (!extension.active) {
        extension.wanted = false;
    }
    if (first_time) {
        IniWrite(kSwitches, name.c_str(), kSwitchedOn);
    }
    Log("extensions: %s %s, network version %d, %s", name.c_str(), extension.Version().c_str(),
        extension.declaration.network_version, extension.active ? "works" : "COULD NOT START");
}

void SwitchOff(Extension& extension) {
    const bool worked = extension.offers.set_active(0) != 0;
    if (worked) {
        extension.slot_saved = {};
    }
    extension.active = !worked;
    extension.failure = worked ? "" : "It could not be switched off. Restart the game to do it.";
    Log("extensions: %s %s", extension.Id().c_str(), worked ? "is switched off" : "COULD NOT BE SWITCHED OFF");
    if (!worked && !extension.OfflineOnly()) {
        return;
    }
    // An extension that is off has no hooks, whatever it says.
    if (const uint32_t left = UnhookDll(extension.dll); left != 0) {
        Log("extensions: %s left %u hooks behind, which are taken out now", extension.Id().c_str(), left);
    }
    if (!worked) {
        // It must not run online, so this is all we can do. What it wrote into the game's memory may still be there.
        extension.active = false;
        extension.wanted = false;
        extension.why_not = "It could not undo its changes. Restart the game before you play online.";
        Notify("The extension %s could not undo its changes. Restart the game before you play online.", extension.Id().c_str());
    }
}

void ReadSwitch(Extension& extension) {
    const int choice = extension.IsRollback() ? kSwitchedOn
                                              : IniRead(kSwitches, extension.Id().c_str(), kSwitchedOn, kSwitchedOff, kStarting);
    extension.wanted = choice == kSwitchedOn;
    if (choice == kStarting) {
        extension.failure = "The game closed while this was starting, so it is switched off. You can try it again.";
    }
    if (choice != kSwitchedOn) {
        Log("extensions: %s is %s", extension.Id().c_str(), choice == kStarting ? "off, because the game closed while it was starting"
                                                                                : "switched off");
    }
}

auto StateOf(const Extension& rollback) -> RollbackState {
    if (rollback.active) {
        return RollbackState::kWorking;
    }
    switch (rollback.problem) {
        case FileProblem::kTooOld: return RollbackState::kTooOld;
        case FileProblem::kTooNew: return RollbackState::kTooNew;
        case FileProblem::kBlocked:
        case FileProblem::kNotADll: return RollbackState::kBlocked;
        default: return RollbackState::kFailed;
    }
}

// Whether the extension should run now.
auto ShouldRun(const Extension& extension) -> bool { return extension.wanted && !(extension.OfflineOnly() && Online()); }

void DoSwitches() {
    for (const auto& each : g_extensions) {
        Extension& extension = *each;
        const bool run = ShouldRun(extension);
        if (run == extension.active || !extension.why_not.empty() || !extension.Anytime() || !extension.failure.empty()) {
            continue;
        }
        // Not in an online match: a rollback could bring back what the extension has just undone in the game's
        // memory, and take away what another one has just changed. Offline-only ones have to go, and do so
        // before the first round.
        if (OnlineSession() && !extension.OfflineOnly()) {
            continue;
        }
        if (run) {
            SwitchOn(extension);
        } else {
            SwitchOff(extension);
        }
    }
}

// ---- The tick. The rollback is the innermost one, so that the others see each tick once, not its replays.

struct {
    uintptr_t app;
    void (*game_tick)();
    size_t next;  // of g_extensions, counted down: the rollback is the first of them
} g_tick;

void __cdecl RunNext() {
    const size_t here = g_tick.next;
    while (g_tick.next > 0) {
        const Extension& extension = *g_extensions[--g_tick.next];
        if (extension.active && extension.offers.around_tick != nullptr) {
            g_may_save = g_may_save && !extension.IsRollback();  // it is in the tick from here on
            const size_t caller = std::exchange(g_caller, g_tick.next);
            extension.offers.around_tick(g_tick.app, &RunNext);
            g_caller = caller;
            g_tick.next = here;
            return;
        }
    }
    g_may_save = false;
    g_tick.game_tick();
    g_tick.next = here;
}

}  // namespace

void ExtensionsLoad(const wchar_t* ini, bool with_rollback) {
    g_core.ini_path = ini;
    const std::wstring mod_folder = GameFolder() + L"bsim\\";
    const std::wstring folder = mod_folder + L"extensions\\";
    for (const std::wstring& name : DllsIn(folder)) {
        if (with_rollback || Lowercase(name) != kRollbackFile) {
            AddFile(folder, name);
        }
    }
    RollbackState state = with_rollback ? RollbackState::kMissing : RollbackState::kOff;
    for (const auto& extension : g_extensions) {
        if (extension->why_not.empty()) {
            ReadSwitch(*extension);
            if (extension->wanted) {
                SwitchOn(*extension);
            }
        }
    }
    if (!g_extensions.empty() && Lowercase(g_extensions[kRollbackIndex]->path) == Lowercase(folder + kRollbackFile)) {
        state = StateOf(*g_extensions[kRollbackIndex]);
    }
    // Version 0.5.0 had the rollback here. This is never loaded, so there can't be two.
    if (GetFileAttributesW((mod_folder + kRollbackFile).c_str()) != INVALID_FILE_ATTRIBUTES) {
        Extension& old = *g_extensions.emplace_back(std::make_unique<Extension>());
        old.file = "bsim\\bsim_rollback.dll";
        old.problem = FileProblem::kTooOld;
        old.why_not = "This is left over from version 0.5.0 and isn't used. You can delete it.";
        Log("extensions: %s is left out. %s", old.file.c_str(), old.why_not.c_str());
    }
    g_listed = true;
    g_state = state;
    if (state != RollbackState::kWorking) {
        Log("ROLLBACK IS NOT AVAILABLE: online matches use the game's own netcode");
    }
}

void ExtensionsOff(const char* why) {
    Log("ROLLBACK IS NOT AVAILABLE: %s. Online matches use the game's own netcode", why);
    g_state = RollbackState::kOff;
}

auto ExtensionCount() -> uint32_t { return g_listed ? static_cast<uint32_t>(g_extensions.size()) : 0; }

auto StatusOf(uint32_t extension) -> ExtensionStatus {
    const Extension& asked = *g_extensions[extension];
    ExtensionStatus status = {.file = asked.file,
                              .id = asked.Id(),
                              .version = asked.Version(),
                              .active = asked.active,
                              .wanted = asked.wanted,
                              .has_switch = asked.why_not.empty() && !asked.IsRollback(),
                              .note = asked.why_not.empty() ? asked.failure : asked.why_not,
    };
    if (status.note.empty() && asked.IsRollback()) {
        status.note = "Always loaded. The Netplay tab can switch it off for your next matches.";
    } else if (status.note.empty() && asked.wanted && asked.OfflineOnly() && Online()) {
        status.note = "Only runs offline. It comes back when you leave the lobby.";
    } else if (status.note.empty() && asked.wanted != asked.active) {
        status.note = asked.Anytime() ? "Changes after this online match." : "Changes when you restart the game.";
    }
    return status;
}

void SwitchExtension(uint32_t extension, bool wanted) {
    Extension& asked = *g_extensions[extension];
    asked.wanted = wanted;
    asked.failure.clear();
    IniWrite(kSwitches, asked.Id().c_str(), wanted ? kSwitchedOn : kSwitchedOff);
}

auto ActiveExtension(uint32_t extension) -> const BsimExtension* {
    const Extension& asked = *g_extensions[extension];
    return asked.active ? &asked.offers : nullptr;
}

auto ActiveDeclarations() -> std::vector<BsimDeclaration> {
    std::vector<BsimDeclaration> active;
    if (g_listed) {
        for (const auto& extension : g_extensions) {
            if (extension->active) {
                active.push_back(extension->declaration);
            }
        }
    }
    return active;
}

auto ExtensionSetting(SettingPlace place) -> int32_t { return g_extensions[place.extension]->values[place.setting]; }

auto ExtensionSettingChoices(SettingPlace place) -> const BsimChoices* {
    const BsimExtension& offers = g_extensions[place.extension]->offers;
    const std::string_view key = offers.settings[place.setting].key;
    for (uint32_t i = 0; i < offers.choice_count; ++i) {
        if (key == offers.choices[i].key) {
            return &offers.choices[i];
        }
    }
    return nullptr;
}

void ChangeExtensionSetting(SettingPlace place, int32_t value) {
    Extension& changed = *g_extensions[place.extension];
    changed.values[place.setting] = value;
    changed.offers.settings[place.setting].set(value);
}

void SaveExtensionSettings(uint32_t extension) {
    const Extension& saved = *g_extensions[extension];
    for (size_t i = 0; i < saved.values.size(); ++i) {
        IniWrite(saved.section.c_str(), saved.offers.settings[i].key, saved.values[i]);
    }
}

void RunTickInExtensions(uintptr_t app, void (*game_tick)()) {
    if (!g_listed) {
        game_tick();
        return;
    }
    ForgetSavesOnline();
    DoSwitches();
    g_tick = {.app = app, .game_tick = game_tick, .next = g_extensions.size()};
    g_may_save = true;
    RunNext();
    g_may_save = false;
}

auto CurrentRollbackState() -> RollbackState { return g_state; }

auto WhyNoRollback() -> const char* {
    switch (g_state.load()) {
        case RollbackState::kNotYet:
        case RollbackState::kWorking: return nullptr;
        case RollbackState::kOff: return "Rollback is off, so online matches use the game's own netcode.";
        case RollbackState::kMissing:
            return "bsim_rollback.dll is missing from the bsim\\extensions folder, so online matches use the game's own netcode.";
        case RollbackState::kBlocked:
            return "Windows can't load bsim_rollback.dll, so online matches use the game's own netcode. The file may be "
                   "damaged, or an antivirus program may be blocking it.";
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

auto Rollback() -> const BsimDeclaration* {
    return g_state == RollbackState::kWorking ? &g_extensions[kRollbackIndex]->declaration : nullptr;
}

auto CurrentConnection() -> std::optional<BsimConnection> {
    BsimConnection connection = {};
    if (Rollback() == nullptr) {
        return {};
    }
    const BsimExtension& rollback = g_extensions[kRollbackIndex]->offers;
    if (rollback.connection == nullptr || rollback.connection(&connection) == 0) {
        return {};
    }
    return connection;
}

void DescribeSavedMemory(const char* label, uint32_t address) {
    if (!g_listed) {
        return;
    }
    for (const auto& extension : g_extensions) {
        if (extension->loaded && extension->offers.describe_memory != nullptr) {
            extension->offers.describe_memory(label, address);
        }
    }
}

}  // namespace bsr

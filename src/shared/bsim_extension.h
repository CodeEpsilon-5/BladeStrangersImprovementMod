#pragma once
// The link between winmm.dll, which loads the mod, and its extensions, such as bsim_rollback.dll.
// Only plain structs, numbers, C strings and functions, because the two may come from different compilers.
// Nothing allocated on one side is freed on the other, and no exception may cross.
//
// An extension is a DLL in bsim\extensions. It exports, extern "C":
//   BsimExtensionDeclaration  a constant that says what it is. winmm.dll reads it from the file, before
//                             any code of the DLL runs, so nothing in it may need code or a pointer
//   BsimLoad                  starts it, and returns what it offers, or null if it can't run at all
//
// docs/extensions.md is the guide for authors. Change it in the same commit as this file.
//
// Raise kBsimInterface when extensions have to be changed or built again: then winmm.dll refuses the ones
// made for another number. New fields at the end of BsimDeclaration, BsimCore or BsimExtension don't need
// that, because those start with their size. Check it before you use a field that an older winmm.dll doesn't
// have. The other structs have no size, so any change to them needs a new number.
//
// With BsimSwitching::kRestart, BsimLoad runs before the game has made its heaps. The game's code is ready,
// but nothing of the game exists yet. With kAnytime, it can also run later, between two ticks, because
// winmm.dll only loads an extension once it is switched on. Always on the game's thread. A loaded extension
// stays in memory until the game closes.
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string_view>

constexpr uint32_t kBsimInterface = 2;
constexpr size_t kBsimIdSize = 16;  // with the zero at the end
constexpr size_t kBsimVersionSize = 17;

// Whether two players can fight each other when only one of them has the extension.
enum class BsimGameplay : uint8_t {
    kUndeclared,  // refused
    kUnchanged,   // the fight plays out the same with and without it
    kChanged,     // both need it, or the match goes out of step
    kOffline,     // may change anything, but is switched off before anything online. Needs kAnytime
};

// When the player can switch the extension on and off.
enum class BsimSwitching : uint8_t {
    kRestart,  // only from the next start of the game
    kAnytime,  // while the game runs: it has `set_active`, and undoes everything it changed
};

// What an extension is. The first two fields stay the same in every version of the interface.
struct BsimDeclaration {
    uint32_t size;
    uint32_t interface_version;  // kBsimInterface
    // Raise it when the extension can't work together with older ones of other players. 0: other players
    // don't need to know about it.
    int32_t network_version;
    BsimGameplay gameplay;
    BsimSwitching switching;
    std::array<char, kBsimIdSize> id;            // 1 to 15 lowercase letters. Other players' mods see it too
    std::array<char, kBsimVersionSize> version;  // 1 to 16 letters, digits, dots, plus and minus signs
};

// For the texts in a declaration. Too long a text doesn't compile.
template <size_t Size>
consteval auto BsimText(std::string_view text) -> std::array<char, Size> {
    if (text.size() >= Size) {
        std::abort();  // which the compiler refuses here
    }
    std::array<char, Size> result = {};
    for (size_t i = 0; i < text.size(); ++i) {
        result[i] = text[i];
    }
    return result;
}

// What the mod of another player in the lobby says about one extension.
struct BsimPeer {
    int32_t network_version;
    int32_t working;  // 0 if it couldn't start on their PC
};

// For the numbers at the bottom of the screen during a match.
struct BsimConnection {
    float ping_ms;
    int32_t rollback_ticks;  // taken back by the longest rollback of the last second
};

// One line in the menu. winmm.dll reads it from bsrollback.ini, draws it and saves it.
struct BsimSetting {
    const char* key;     // in the ini
    const char* label;   // in the menu
    const char* note;    // shown under it, or null
    const char* format;  // for the number, like "%d frames"; null shows a checkbox for 0 and 1
    int32_t lowest, highest, standard;
    // Called before the first tick, then whenever the player changes it. The game's thread.
    void(__cdecl* set)(int32_t value);
};

// Names for the numbers of a setting. The menu then shows a list of them instead of a slider.
struct BsimChoices {
    const char* key;           // of the setting
    const char* const* names;  // UTF-8, one for each number from `lowest` to `highest`
    uint32_t name_count;       // highest - lowest + 1, or winmm.dll leaves the extension out
};

// A list in the extension's tab, under its settings, that the player picks an entry from. The menu asks for the
// entries each time it is drawn, so they can change at any time. winmm.dll saves nothing of it. All functions
// run on the game's thread, in the middle of a frame.
struct BsimList {
    const char* label;
    const char* empty;  // shown if there are no entries, or null
    uint32_t(__cdecl* count)();
    // UTF-8. Only has to stay valid until the next call. Not called for entries that are scrolled out of view.
    const char*(__cdecl* name)(uint32_t index);
    int32_t(__cdecl* chosen)();  // the entry to highlight, or -1
    // The player clicked on this entry. Also called for the one that is highlighted already.
    void(__cdecl* choose)(uint32_t index);
};

// What came of saving or loading the match.
enum class BsimSaveResult : uint8_t {
    kDone,
    kNoRollback,  // bsim_rollback.dll does the work, and it isn't there or doesn't work
    kOnline,      // never in a lobby or an online match
    kNoMatch,     // there is no fight on the screen
    kNoSave,      // nothing saved yet, or in another round, or before going online
    kNotNow,      // not called from `around_tick` before the tick, or a test of the rollback runs
    kNoSlot,      // only from `save_slot` and `load_slot`: there is no slot with this number
    kNoRoom,      // only from `save_slot`: the slots of all extensions together have used up their memory
};

// What winmm.dll offers. Valid until the game closes.
struct BsimCore {
    uint32_t size;
    const char* loader_version;
    const wchar_t* ini_path;

    // Any thread. One line, without a line break.
    void(__cdecl* log)(const char* text);
    // Puts `detour` in place of a function of the game, and the way to call the original in `original`.
    // `what` is for the log. Returns 0 if that failed. Again after `unhook`, it puts the detour back.
    int32_t(__cdecl* hook)(uint32_t rva, void* detour, void** original, const char* what);
    // Puts the game's own function back. Only for hooks of the same extension, with the same detour.
    int32_t(__cdecl* unhook)(uint32_t rva, void* detour);

    // The game's thread only.
    // Whether that player has the extension with this id switched on. Fills in `peer` if so.
    int32_t(__cdecl* find_peer)(uint64_t steam_id, const char* extension, BsimPeer* peer);
    uint32_t(__cdecl* lobby_size)();

    // Saves the match, or goes back to the save. Only from `around_tick`, before it calls `run_tick`, or
    // instead of that. This is one save, which all extensions share, and it can be loaded any number of times.
    // It has the whole state of the game, but not the memory of extensions.
    BsimSaveResult(__cdecl* save_match)();
    BsimSaveResult(__cdecl* load_match)();

    // Since winmm.dll 0.6.1. Every extension also has slots of its own, from 0 to `slot_count` - 1, for more saves.
    // The rules are the same. Going back to any save, in a slot or not, drops all saves that were made after it,
    // those of other extensions too: loading them then gives kNoSave.
    uint32_t slot_count;
    BsimSaveResult(__cdecl* save_slot)(uint32_t slot);
    BsimSaveResult(__cdecl* load_slot)(uint32_t slot);
};

// What an extension offers. Functions that it doesn't need may be null.
struct BsimExtension {
    uint32_t size;
    int32_t working;  // 0 if it couldn't start. Its functions below aren't called then

    // Required for kAnytime, and null for kRestart. The game's thread, between two ticks. 1: start changing
    // the game, 0: undo all of it, hooks included. BsimLoad itself must not change anything then. Returns 0
    // if it failed: the extension then stays as it was.
    int32_t(__cdecl* set_active)(int32_t active);

    const char* tab;  // name of its own tab in the menu, which it gets if it has settings or lists
    const BsimSetting* settings;
    uint32_t setting_count;

    // The game's thread. Runs instead of each tick of the game, and calls `run_tick` for the tick itself.
    // `run_tick` runs the next extension, and the last one of those, the rollback, runs the game's own tick,
    // more than once if it has to replay. `app` is the game's application object.
    void(__cdecl* around_tick)(uintptr_t app, void(__cdecl* run_tick)());
    // Only for the rollback. The game's thread, every frame. Returns 0 if there is nothing to show.
    int32_t(__cdecl* connection)(BsimConnection* connection);
    // Any thread, during a crash: logs what the extension knows about the memory at this address.
    void(__cdecl* describe_memory)(const char* label, uint32_t address);
    // Only for the rollback: what BsimCore's functions of the same names do, after winmm.dll's own checks.
    BsimSaveResult(__cdecl* save_match)();
    BsimSaveResult(__cdecl* load_match)();

    // Since winmm.dll 0.6.1. An older one shows a slider if the setting has a `format`, and a checkbox if not.
    const BsimChoices* choices;
    uint32_t choice_count;

    // Since winmm.dll 0.6.1. An older one doesn't show them.
    const BsimList* lists;
    uint32_t list_count;
    // Only for the rollback, like `save_match`. winmm.dll gives every slot of every extension its own `place`.
    BsimSaveResult(__cdecl* save_slot)(uint32_t place);
    BsimSaveResult(__cdecl* load_slot)(uint32_t place);
};

using BsimLoadFunction = const BsimExtension*(__cdecl*)(const BsimCore* core);

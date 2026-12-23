#pragma once
// The link between winmm.dll, which loads the mod, and its extensions, such as bsim_rollback.dll.
// Only plain structs, numbers, C strings and functions, because the two may come from different compilers.
// Nothing allocated on one side is freed on the other, and no exception may cross.
//
// An extension exports two functions, extern "C":
//   BsimInterface  returns kBsimInterface
//   BsimLoad       starts it, and returns what it offers, or null if it can't run at all
//
// docs/extensions.md is the guide for authors. Change it in the same commit as this file.
//
// Raise kBsimInterface when extensions have to be changed or built again: then winmm.dll refuses the ones
// made for another number. New fields at the end of BsimCore or BsimExtension don't need that, because those
// start with their size. Check it before you use a field that an older winmm.dll doesn't have. The other
// structs have no size, so any change to them needs a new number.
//
// BsimLoad runs before the game has made its heaps, on the game's thread. The game's code is ready, but
// nothing of the game exists yet. A loaded extension stays until the game closes.
#include <cstdint>

constexpr uint32_t kBsimInterface = 1;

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

// What winmm.dll offers. Valid until the game closes.
struct BsimCore {
    uint32_t size;
    const char* loader_version;
    const wchar_t* ini_path;

    // Any thread. One line, without a line break.
    void(__cdecl* log)(const char* text);
    // Puts `detour` in place of a function of the game, and the way to call the original in `original`.
    // `what` is for the log. Returns 0 if that failed.
    int32_t(__cdecl* hook)(uint32_t rva, void* detour, void** original, const char* what);

    // The game's thread only.
    // Whether that player's mod has the extension with this id. Fills in `peer` if so.
    int32_t(__cdecl* find_peer)(uint64_t steam_id, const char* extension, BsimPeer* peer);
    uint32_t(__cdecl* lobby_size)();
};

// Whether two players can fight each other when only one of them has the extension.
enum class BsimGameplay : uint8_t {
    kUndeclared,  // refused
    kUnchanged,   // the fight plays out the same with and without it
    kChanged,     // both need it, or the match goes out of step
};

// What an extension offers. Functions that it doesn't need may be null.
struct BsimExtension {
    uint32_t size;
    const char* id;       // short, letters only: other players' mods see it too
    const char* version;  // at most 16 characters, no spaces
    // Raise it when the extension can't work together with older ones of other players. 0: sends nothing.
    int32_t network_version;
    BsimGameplay gameplay;
    int32_t working;   // 0 if it couldn't start. Its functions below aren't called then

    // Its own tab in the menu. `section` is where its settings are in the ini.
    const char* tab;
    const char* section;
    const BsimSetting* settings;
    uint32_t setting_count;

    // The game's thread. Runs instead of each tick of the game, and calls `run_tick` for the tick itself:
    // once, or as often as it wants to replay. `app` is the game's application object.
    void(__cdecl* around_tick)(uintptr_t app, void(__cdecl* run_tick)());
    // The game's thread, every frame. Returns 0 if there is nothing to show.
    int32_t(__cdecl* connection)(BsimConnection* connection);
    // Any thread, during a crash: logs what the extension knows about the memory at this address.
    void(__cdecl* describe_memory)(const char* label, uint32_t address);
};

using BsimInterfaceFunction = uint32_t(__cdecl*)();
using BsimLoadFunction = const BsimExtension*(__cdecl*)(const BsimCore* core);

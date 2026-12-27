# Writing an extension

An extension is a 32-bit DLL that `winmm.dll` loads into the game, like the rollback, `bsim_rollback.dll`.
This guide says how an extension is built up and what it can use.
[bsim_extension.h](../src/shared/bsim_extension.h) is the interface itself. If the two differ, the header is right, and
please report it.

**Interface version: 2** (needs `winmm.dll` 0.6.0, and 0.6.1 for [lists of names](#lists-of-names),
[lists that change](#lists-that-change) and [more saves](#more-than-one-save))

To install an extension, players put its DLL into `bsim\extensions\`, next to `game.exe`. The Extensions tab of the menu
(F1) lists every DLL there, says why one isn't loaded, and has a switch for each.

## What works now, and what doesn't yet

| Part | Now | Planned |
|---|---|---|
| Loading | Every valid DLL in `bsim\extensions\`, at most 16 | |
| Switching on and off | While the game runs, if the extension can undo its changes | |
| Extensions that only run offline, like training tools | Switched off before anything online | |
| Saving and loading the match | One save for all, and 8 slots for each extension. Offline, for the round they were made in | |
| Extensions that change how online fights play out | Refused, always | Allowed if both players have the same ones switched on. See [the gameplay flag](#the-gameplay-flag) |
| Menu | A tab with checkboxes, sliders, dropdown lists, and lists that can change | Drawing a tab yourself: undecided |

Planned parts can still change.

## Where things go

| What | Where |
|---|---|
| Source of an extension in this repository | `src/extensions/<name>/` |
| Code that `winmm.dll` and extensions both use | `src/shared/` |
| The loader's side: checking the file, loading, settings, menu | `src/loader/extension_file.h`, `extensions.*`, `menu.*` |
| The rollback's side, as a real example | `src/extensions/rollback/rollback_main.cpp`, `rollback_link.*` |
| Smaller examples | `src/extensions/display/` has dropdown lists, `src/extensions/viewer/` a list that changes and slots |

An extension never includes anything from `src/loader/` or from another extension. Each DLL gets its own copy of the
code in `src/shared/`, so that code can't hold state that they would have to share.

## What an extension exports

Every extension exports two things, as `extern "C"`:

- **`BsimExtensionDeclaration`** is a constant that says what the extension is.
- **`BsimLoad`** is a `__cdecl` function. It gets a `BsimCore` with what `winmm.dll` offers, and returns a
  `BsimExtension` with what the extension offers. That struct, and everything it points to, has to stay valid until the
  game closes.

`winmm.dll` reads the declaration **from the file, before it loads the DLL**. So it can leave out a DLL that is broken,
64-bit, not an extension, or made for another interface, without running any of its code. The declaration therefore
has to be a real constant (`constexpr` makes sure of that) and has no pointers.

## How it is loaded

The rollback comes first, then the others in the order of their file names, without regard to upper and lower case. Each
one that is switched on goes through these steps, all on the game's thread:

1. The DLL is loaded. Don't do anything in `DllMain`.
2. `BsimLoad` runs.
3. `set` runs once for each setting, with the value from the ini.
4. With `kAnytime`, `set_active(1)` runs.

The code of an extension that is switched off doesn't run at all. A loaded extension stays in memory until the game
closes, also when it is switched off later.

If something goes wrong:

- **It can't run:** return null from `BsimLoad`, or set `working` to 0. None of its functions are called then. Hooks
  that it already placed stay, so they must do no harm.
- **It crashes the game in one of these steps:** the next start leaves it out, and the menu says so. The player can switch
  it on again. This doesn't cover crashes later on. The mod can't stop those, so a player then has to delete the DLL.
- **Two extensions have the same id:** only the first one is loaded.

## A complete example

It adds a checkbox, counts the game's ticks and logs the count. It can be switched on and off at any
time. `tests/extension_guide_test.sh` compiles exactly this code, and `tests/loader_test.sh` also runs it.

```cpp
#include <array>
#include <cstdint>
#include <cstdio>

#include "bsim_extension.h"

namespace {

const BsimCore* g_core = nullptr;
bool g_log_ticks = true;
uint32_t g_ticks = 0;

void __cdecl SetLogTicks(int32_t value) { g_log_ticks = value != 0; }

void __cdecl AroundTick(uintptr_t /*app*/, void(__cdecl* run_tick)()) {
    run_tick();  // leave this out and the game stands still
    ++g_ticks;
    constexpr uint32_t kTicksPerSecond = 60;
    if (g_log_ticks && g_ticks % kTicksPerSecond == 0) {
        std::array<char, 64> line = {};
        std::snprintf(line.data(), line.size(), "example: %u ticks", static_cast<unsigned>(g_ticks));
        g_core->log(line.data());
    }
}

int32_t __cdecl SetActive(int32_t active) {
    // This example changes nothing in the game. Otherwise, place your hooks here if `active` is 1, and undo
    // everything if it is 0.
    g_core->log(active != 0 ? "example: on" : "example: off");
    return 1;
}

constexpr auto kSettings = std::to_array<BsimSetting>({
    {.key = "log_ticks",
     .label = "Log the ticks",
     .note = "Writes a line to bsrollback.log every second.",
     .format = nullptr,  // a checkbox
     .lowest = 0,
     .highest = 1,
     .standard = 1,
     .set = &SetLogTicks,
    },
});

BsimExtension g_extension = {};

}  // namespace

extern "C" __declspec(dllexport) constexpr BsimDeclaration BsimExtensionDeclaration = {
    .size = sizeof(BsimDeclaration),
    .interface_version = kBsimInterface,
    .network_version = 0,  // other players don't need to know about it
    .gameplay = BsimGameplay::kUnchanged,
    .switching = BsimSwitching::kAnytime,
    .id = BsimText<kBsimIdSize>("example"),
    .version = BsimText<kBsimVersionSize>("1.0.0"),
};

extern "C" __declspec(dllexport) auto __cdecl BsimLoad(const BsimCore* core) -> const BsimExtension* {
    g_core = core;
    g_extension.size = sizeof(g_extension);
    g_extension.working = 1;
    g_extension.set_active = &SetActive;
    g_extension.tab = "Example";
    g_extension.settings = kSettings.data();
    g_extension.setting_count = kSettings.size();
    g_extension.around_tick = &AroundTick;
    return &g_extension;
}
```

## What an extension says about itself

`BsimDeclaration`, all of it required:

| Field | Meaning |
|---|---|
| `size`, `interface_version` | `sizeof(BsimDeclaration)` and `kBsimInterface` |
| `network_version` | Raise it when the extension can't work together with older ones of other players. 0 is for extensions that other players don't need to know about: then the lobby doesn't show it to them |
| `gameplay` | [The gameplay flag](#the-gameplay-flag) |
| `switching` | [When it can be switched on and off](#switching-on-and-off) |
| `id` | 1 to 15 lowercase letters. It never changes, because the ini and other players' mods use it. `rollback`, `loader` and `rematch` are taken |
| `version` | For people to read: 1 to 16 letters, digits, dots, plus and minus signs. Only for the extensions that are part of the mod, `winmm.dll` also compares it with the latest release, to tell the player about an update |

`BsimExtension`. Leave functions that you don't need null:

| Field | Meaning |
|---|---|
| `size` | `sizeof(BsimExtension)` |
| `working` | 1, or 0 if it couldn't start |
| `set_active` | [Switches it on and off](#switching-on-and-off). Required for `kAnytime`, null for `kRestart` |
| `tab` | The name of its tab in the menu, which it gets if it has settings or lists. Null uses the id |
| `settings`, `setting_count` | [Its settings](#settings), or null and 0 |
| `choices`, `choice_count` | [Names](#lists-of-names) for the numbers of some settings, or null and 0 |
| `lists`, `list_count` | [Lists that change](#lists-that-change) while the game runs, or null and 0 |
| `around_tick` | [Runs in place of each tick](#ticks) of the game |
| `connection`, `save_match`, `load_match`, `save_slot`, `load_slot` | Only for the rollback |
| `describe_memory` | Logs what the extension knows about an address during a crash. Any thread, also while it is switched off |

## Switching on and off

| Value | When |
|---|---|
| `kAnytime` | The extension has `set_active`, and can undo everything it changes |
| `kRestart` | It can't. A switch in the menu then only counts from the next start of the game |

With `kAnytime`:

- `BsimLoad` changes nothing in the game. It may run at the start, before the game has made its heaps, or later between
  any two ticks, when the player switches the extension on for the first time.
- `set_active(1)` starts to change the game. `set_active(0)` undoes all of it: hooks, patched code and data, and threads
  that you started. Take hooks out with `unhook`, not with a flag that they check.
- Return 1 if it worked. After a 0, the extension counts as it was before, and the menu says that it failed.
- While it is off, `around_tick` and `set` aren't called, and other players see that it is off.

With `kRestart`, the extension starts to change the game in `BsimLoad`. That always runs at the start, before the game
has made its heaps, so none of the game's objects exist yet.

**During an online match, nothing is switched on or off**, except that offline-only extensions go off if they are still
on. `winmm.dll` waits until the match is over. A rollback goes back to an earlier state of the game's memory, so it
could bring back changes that were just undone.

## The gameplay flag

`gameplay` says whether two players can fight each other when only one of them has the extension:

| Value | When |
|---|---|
| `kUnchanged` | The fight plays out the same with and without it, like a color or a menu |
| `kOffline` | It may change anything, but only runs [offline](#offline-only-extensions). Pausing the game, skipping ticks, and saving and loading the match need this |
| `kChanged` | Anything else: moves, damage, speed, the random numbers that decide the fight, or the order of ticks |
| `kUndeclared` | The value if you forget it. The file is refused |

If you aren't sure, use `kChanged`. A wrong `kUnchanged` puts the two games out of step.

**For now, `winmm.dll` refuses every `kChanged` extension**, also offline. This is planned, and not built yet:

- An online match can only start if both fighters have the same `kChanged` extensions switched on, with the same network
  versions. Ones that are installed but switched off don't count.
- They can't be switched from Ready until the match is over, rematches included.
- `kChanged` extensions never run in Ranked, not even if both players have them.

### Offline-only extensions

`winmm.dll` calls `set_active(0)` before the first tick after the player enters a lobby, and `set_active(1)` once they
have left it. That covers rooms, casual and ranked matches, because they all start in a lobby, and everything in
between, such as Ready and rematches. If Steam doesn't report the lobby, it happens when the match's session starts,
which is before the first round.

- An offline-only extension needs `kAnytime`, and 0 as its network version, because others never see it.
- While it is off, its `around_tick` doesn't run. So the game can't stay paused, whatever the extension did before.
- Reset your own state in `set_active(0)`, such as a pause or a slower speed, or it is still there when you come back.
- If `set_active(0)` returns 0, `winmm.dll` takes the extension's hooks out by itself. The extension then stays off until
  the next start, and the player is told to restart the game before playing online. Changes in the game's memory can't
  be undone that way, so don't rely on it.

## Settings

An extension lists its settings, and `winmm.dll` does the rest: it reads them from `bsrollback.ini`, draws them in the
menu and saves them.

- `format` null gives a checkbox, with 0 and 1. A format for one number, like `"%d frames"`, gives a slider from
  `lowest` to `highest`.
- `standard` is used if the ini has no value.
- `note` is a line of text under the setting, or null.
- `set` is called once for every setting before the extension starts, then each time the player changes one. During a
  drag of a slider, that is on every step. It runs while the menu is drawn, in the middle of a frame. So only remember
  the value there, and change the game or its window in `around_tick`, before `run_tick`.
- `key` is what players have in their ini, so don't rename it later.
- The settings are in the section `[extension.<id>]` of the ini. The rollback keeps its older section, `[netplay]`.

Settings are whole numbers. Keep keys to plain ASCII, because the ini doesn't have more. Text for the menu is UTF-8, but
whether a letter shows depends on the player's fonts, so ASCII is the safe choice there too. An extension can keep
anything else in its own section of the file at `ini_path`, but then has to read and write it itself.

The section `[extensions]` has the switches: 1 is on, 0 is off, and 2 stays behind if the game crashed while the
extension was starting.

### Lists of names

With `winmm.dll` 0.6.1 or later, a setting can be a dropdown list. It stays a whole number from `lowest` to `highest`,
and `choices` names each of them:

```cpp
constexpr auto kSpeedNames = std::to_array<const char*>({"Slow", "Normal", "Fast"});  // for 0, 1 and 2
constexpr auto kChoices = std::to_array<BsimChoices>({
    {.key = "speed", .names = kSpeedNames.data(), .name_count = kSpeedNames.size()},
});
```

`BsimLoad` then sets the fields `choices` and `choice_count` to that list, as it does with the settings.

- `key` is the one of the setting. `name_count` has to be `highest - lowest + 1`. If a key fits no setting, appears twice,
  or a name is missing or empty, the extension is left out.
- The names are fixed once `BsimLoad` returns, and have to stay valid until the game closes.
- The ini has the number, not the name. So don't change later what a number means. If the list depends on the PC, like
  its monitors, the same number can mean something else the next time, so be ready for one that doesn't fit.
- Older versions of `winmm.dll` ignore `choices`. Set `format` too, like `"%d"`, and they show a slider.

### Lists that change

A dropdown list has fixed names. For anything that comes and goes while the game runs, like files, `winmm.dll` 0.6.1 or
later can show a `BsimList`. It is in the extension's tab, under the settings, and scrolls if it has more than 8 entries.
The last list of a tab shows more of them if the player makes the menu taller.
The menu asks for the entries each time it is drawn, so there is nothing to refresh:

```c++
std::vector<std::string> g_names;
int32_t g_chosen = -1;

auto __cdecl Count() -> uint32_t { return g_names.size(); }
auto __cdecl Name(uint32_t index) -> const char* { return g_names[index].c_str(); }
auto __cdecl Chosen() -> int32_t { return g_chosen; }
void __cdecl Choose(uint32_t index) { g_chosen = static_cast<int32_t>(index); }  // around_tick does the rest

constexpr auto kLists = std::to_array<BsimList>({
    {.label = "Replays", .empty = "No replays yet", .count = &Count, .name = &Name, .chosen = &Chosen, .choose = &Choose},
});
```

`BsimLoad` then sets the fields `lists` and `list_count` to that list.

- All four functions are required, and run on the game's thread while the menu is drawn, in the middle of a frame. So
  **don't read files or folders in them**, and in `choose` only remember the entry. Act on it in `around_tick`.
- If another thread fills your list, hand the result over in `around_tick`. The entries must not change between `count`
  and the last `name` of the same frame.
- `count` may be up to 100,000. Anything above that counts as a mistake, and the list then shows no entries.
- `name` is only called for the rows that show. The text has to stay valid until the next call, so one buffer is enough.
- `chosen` is the entry to highlight, or -1. If entries are added or removed, keep it on the right one yourself.
- `choose` is called for each click, also on the highlighted entry.
- `empty` is shown if there are no entries, or null for a standard text.
- Nothing of the list is saved in the ini.
- Older versions of `winmm.dll` ignore `lists`.

## Ticks

`around_tick(app, run_tick)` runs in place of each tick, 60 times a second, and calls `run_tick` for the tick itself.
With more than one extension, `run_tick` runs the next one. The last in the order of loading is the outermost, and the
rollback is always the innermost. So your code runs once for each tick that players see, and not again when the rollback
replays some.

A `kOffline` extension may leave `run_tick` out to pause the game, or call it more than once to skip ahead. All others
have to call it exactly once every time.

### Performance

A frame has 16.7 ms for the game, the mod and drawing together, and with a long rollback, about 16 ticks run in one frame.
So it matters where your code runs:

- **`around_tick`** runs once per frame, also during a rollback.
- **A hook inside the tick** runs again for each replayed tick, so up to about 16 times in one frame.

Aim for under 0.1 ms per tick for the whole extension on a fast PC. Don't allocate memory, write to the log or read files
on every tick. [performance.md](performance.md) has the targets, and what we measured so far.

## Saving and loading the match

`save_match` saves the whole state of the game, and `load_match` goes back to it. The rollback does the work, with the
same code as in online matches.

- Call them **from `around_tick`, before `run_tick`** or instead of it. To react to a key or a setting, remember it and
  do it in the next `around_tick`.
- There is **one save** that all extensions share. A new save replaces the old one, and it can be loaded any number
  of times. If you need your own, or more, use [slots](#more-than-one-save).
- It counts only for the round it was made in. It is gone after that round, and after the player was in a lobby.
- It doesn't have your extension's own memory. Save and restore that yourself, if it belongs to the match.
- The first save of a match copies everything, so it takes longer than later ones.
- It adds nothing to a rollback online, because it is refused there and the save is dropped.

Both return a `BsimSaveResult`:

| Result | Meaning |
|---|---|
| `kDone` | It worked |
| `kNoRollback` | `bsim_rollback.dll` is missing, couldn't start, or is switched off with `state=0` in the ini. "Use rollback online" in the menu doesn't matter here |
| `kOnline` | The player is in a lobby or an online match. It never works there |
| `kNoMatch` | There is no fight on the screen, for example in a menu or while loading |
| `kNoSave` | There is nothing to load |
| `kNotNow` | Called at the wrong moment, or a test of the rollback is running (only in test builds) |
| `kNoSlot` | Only for slots: there is none with this number |
| `kNoRoom` | Only for `save_slot`: the slots of all extensions together have used up their memory |

### More than one save

With `winmm.dll` 0.6.1 or later, `save_slot(slot)` and `load_slot(slot)` do the same with more saves. Each extension has
slots of its own, from 0 to `slot_count - 1`. There are 8 now, but use `slot_count`, because that may change. The rules
above count for them too.

An older `winmm.dll` doesn't have these fields, so check once in `BsimLoad`:

```c++
const bool has_slots = core->size > offsetof(BsimCore, load_slot);
```

**Going back drops every save that is newer than the one you load**, no matter in which slot, or from which extension.
Loading one of those then gives `kNoSave`. Older saves stay, and so does the one you loaded, so it can be loaded again
and again. That fits going back step by step, or trying again from one moment. It doesn't fit switching back and forth
between two moments. The same goes for the shared save: loading it drops newer slots, and loading a slot drops it if it is
newer. So always be ready for `kNoSave`.

Saving into a slot that is in use replaces it. It then counts as the newest save, and the others stay.

- **Memory:** a slot only keeps what changed since the save before it. In our logs, saves a few seconds apart in the same
  round took 1 to 3 MB each. That is on top of the first save, which has about 200 MB that the rollback needs online
  anyway.
- **`kNoRoom`** comes once the older saves have 64 MB together. Replacing a slot still works then, and so does the shared
  save.
- **Time:** a save took 2 to 5 ms on our Linux test PC, and 15 to 40 ms where the system can't tell which memory was
  written. So don't save on every tick. Once a second is fine.
- Switching the extension off empties its slots. Their memory still counts towards the 64 MB until the round is over.
- With a `bsim_rollback.dll` before 0.5.2, both return `kNoRollback`.

## What `winmm.dll` offers

These are the fields of `BsimCore`. It stays valid until the game closes.

| Field | Meaning |
|---|---|
| `size` | Size of the struct in this `winmm.dll`. See [versions](#versions-of-the-interface) |
| `loader_version` | Version of `winmm.dll`, for the log. Don't decide anything by it |
| `ini_path` | Full path of `bsrollback.ini` |
| `log` | Writes one line to `bsrollback.log`. Any thread. Start it with the extension's name |
| `hook` | Puts your function in place of one of the game's. Returns 0 if that failed |
| `unhook` | Puts the game's function back. `hook` with the same detour then hooks it again |
| `find_peer` | Whether another player in the lobby has the extension with this id switched on. The game's thread only |
| `lobby_size` | How many players are in the lobby. The game's thread only |
| `save_match`, `load_match` | [Save and load the match](#saving-and-loading-the-match) |
| `slot_count`, `save_slot`, `load_slot` | [More saves](#more-than-one-save), for each extension. From 0.6.1 |

`hook` takes an offset from the start of `game.exe`. The known ones are in
[addresses.h](../src/shared/addresses.h). In this repository, use `HookGame` from [hook.h](../src/shared/hook.h), which
keeps the types. A function of the game can only be hooked by one detour, also between different DLLs: another one fails,
even after an `unhook`. Search the source for `HookGame` to see which are taken.

## Rules

- Nothing allocated by one DLL is freed by the other, and no C++ exception leaves an extension.
- Only the game's thread may touch the game's objects. All functions of an extension run on it, except
  `describe_memory`.
- The rollback runs ticks more than once. A hook inside a tick is called again for each replay, and memory outside the
  game's heaps isn't turned back. [AGENTS.md](../AGENTS.md) has the rules for code that runs in a tick.
- Check an address or an object before you use it, and leave the game alone if it isn't what you expect.
- An extension can do everything that the game can do on a player's PC. Don't hide what it does, and only install
  extensions from people you trust.

## Building one

Extensions have to be 32-bit. The header needs C++20 and nothing else, so an extension can also be built outside this
repository. With the compiler from [the README](../README.md#build), in the root of the repository:

```sh
i686-w64-mingw32-g++ -std=c++20 -O2 -shared -static -Isrc/shared example.cpp -o example.dll
```

`-static` puts GCC's own libraries into the DLL, which players otherwise wouldn't have.

For an extension in this repository:

1. Put its files in `src/extensions/<name>/`.
2. In `CMakeLists.txt`, add a library for it like `bsim_display`. Add its name to the `set_target_properties` that puts the
   extensions into `bsim/extensions`, and to both `foreach(dll ...)` lists with all the DLLs. The second one is for the
   lint.
3. Give it a version of its own in `<name>_version.h`, like
   [display_version.h](../src/extensions/display/display_version.h). The release scripts read it there.
4. If players should get it, add its name to `EXTENSIONS` in `release/make_release.sh`, and describe it in
   `release/README.txt` and `release/NOTES.md`.
5. Add it to the tables in [README.md](../README.md#layout) and [AGENTS.md](../AGENTS.md#compatibility-between-versions).

## Versions of the interface

`winmm.dll` only loads extensions with exactly its own `kBsimInterface`. Otherwise, it leaves them out and says why in
the log and the menu. Interface 1 was only in version 0.5.0, for the rollback.

- **`BsimDeclaration`, `BsimCore` and `BsimExtension` can grow at the end** without a new number, because
  they start with their size. An older extension keeps working, and fields that it doesn't know count as zero. An
  extension that uses a newer field of `BsimCore` first has to check that `core->size` reaches past it.
- **Everything else needs a new number:** removing, moving or changing a field, giving one another meaning, or any
  change to `BsimSetting`, `BsimChoices`, `BsimList`, `BsimPeer` or `BsimConnection`, which have no size.

A new number means that every extension has to be built again, so avoid it if a new field will do.

Any change to the interface has to update this guide in the same commit: the tables, the example and, if it went up, the
number at the top. `tests/extension_guide_test.sh` checks the number, the links inside this guide and that the example
still compiles, but not the rest.

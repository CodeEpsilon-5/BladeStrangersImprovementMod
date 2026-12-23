# Writing an extension

An extension is a 32-bit DLL that `winmm.dll` loads into the game. The rollback, `bsim/bsim_rollback.dll`, is the first
one. This guide says how an extension is built up and what it can use.
[bsim_extension.h](../src/shared/bsim_extension.h) is the interface itself. If the two differ, the header is right, and
please report it.

**Interface version: 1**

## What works now, and what doesn't yet

`winmm.dll` 0.5.0 loads **only the rollback**. The interface is ready for other extensions, but the parts of the loader
that they need are still missing:

| Part | Now | Planned |
|---|---|---|
| Loading | Only `bsim\bsim_rollback.dll`, with the id `rollback` | Every DLL in `bsim\extensions\` |
| Gameplay flag | Must be `kUnchanged`, because the rollback's is | See [the gameplay flag](#the-gameplay-flag) |
| Menu | The rollback's settings, on the Netplay tab. `tab` isn't read yet | A tab for each extension |
| Drawing a tab yourself | Not possible, only a list of settings | Undecided |
| `around_tick` | One extension, the rollback | Undecided for more than one |
| Other players | Only the rollback is announced in the lobby | Every extension with a network version |

So you can write and compile an extension today, but players can't use it yet. Planned parts can still change.

## Where things go

| What | Where |
|---|---|
| Source of an extension in this repository | `src/extensions/<name>/` |
| Code that `winmm.dll` and extensions both use | `src/shared/` |
| The loader's side: loading, settings, menu | `src/loader/extensions.*`, `src/loader/menu.*` |
| The rollback's side, as a real example | `src/extensions/rollback/rollback_main.cpp`, `rollback_link.*` |

An extension never includes anything from `src/loader/` or from another extension. Each DLL gets its own copy of the
code in `src/shared/`, so that code can't hold state that they would have to share.

## The two functions

Every extension exports two functions, as `extern "C"` and `__cdecl`:

- **`BsimInterface`** returns `kBsimInterface`. `winmm.dll` calls it first, and doesn't touch the DLL again if the number
  isn't its own.
- **`BsimLoad`** gets a `BsimCore` with what `winmm.dll` offers. It starts the extension and returns a `BsimExtension`
  with what the extension offers. That struct, and everything it points to, has to stay valid until the game closes.

`BsimLoad` normally runs on the game's thread before the game has made its heaps. The game's code is ready to be hooked,
but none of its objects exist yet. Don't do anything in `DllMain`. An extension is never unloaded.

If something goes wrong, there are two ways to say so:

- Return null if the extension can't run at all.
- Set `working` to 0 if it couldn't start. `winmm.dll` then calls none of its functions. Hooks that you already placed
  stay, so they must do no harm.

## A complete example

It adds a checkbox, counts the game's ticks and logs the count. `tests/extension_guide_test.sh` compiles exactly this
code, and `tests/loader_test.sh` also runs it.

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

extern "C" __declspec(dllexport) auto __cdecl BsimInterface() -> uint32_t { return kBsimInterface; }

extern "C" __declspec(dllexport) auto __cdecl BsimLoad(const BsimCore* core) -> const BsimExtension* {
    g_core = core;
    g_extension.size = sizeof(g_extension);
    g_extension.id = "example";
    g_extension.version = "1.0.0";
    g_extension.network_version = 0;  // other players don't need to know about it
    g_extension.gameplay = BsimGameplay::kUnchanged;
    g_extension.working = 1;
    g_extension.tab = "Example";
    g_extension.section = "example";
    g_extension.settings = kSettings.data();
    g_extension.setting_count = kSettings.size();
    g_extension.around_tick = &AroundTick;
    return &g_extension;
}
```

## What an extension says about itself

These are the fields of `BsimExtension`. Leave functions that you don't need null.

| Field | Meaning |
|---|---|
| `size` | `sizeof(BsimExtension)` |
| `id` | A short name of letters only. It never changes, because other players' mods look for it |
| `version` | For people to read: at most 16 characters, without spaces |
| `network_version` | Raise it when the extension can't work together with older ones of other players. 0 is for extensions that other players don't need to know about |
| `gameplay` | [The gameplay flag](#the-gameplay-flag). Required |
| `working` | 1, or 0 if it couldn't start |
| `tab` | The name of its tab in the menu (not read yet) |
| `section` | The section of `bsrollback.ini` with its settings |
| `settings`, `setting_count` | [Its settings](#settings), or null and 0 |
| `around_tick` | Runs in place of each tick of the game, and calls `run_tick` for the tick itself |
| `connection` | Ping and rollback, for the numbers on the screen during a match. Only for netcode |
| `describe_memory` | Logs what the extension knows about an address during a crash. Any thread |

## The gameplay flag

`gameplay` says whether two players can fight each other when only one of them has the extension:

| Value | When |
|---|---|
| `kUnchanged` | The fight plays out the same with and without it, like a color or a menu |
| `kChanged` | Anything else: moves, damage, speed, the random numbers that decide the fight, or the order of ticks |
| `kUndeclared` | The value if you forget it. The extension is refused |

If you aren't sure, use `kChanged`. A wrong `kUnchanged` puts the two games out of step.

**Planned, not built yet.** `winmm.dll` 0.5.0 checks the flag when it loads the DLL, but doesn't compare players:

- An online match can only start if both fighters have the same `kChanged` extensions, with the same network versions.
- `kChanged` extensions never run in Ranked, not even if both players have them.

## Settings

An extension lists its settings, and `winmm.dll` does the rest: it reads them from `bsrollback.ini`, draws them in the
menu and saves them.

- `format` null gives a checkbox, with 0 and 1. A format for one number, like `"%d frames"`, gives a slider from
  `lowest` to `highest`.
- `standard` is used if the ini has no value.
- `note` is a line of text under the setting, or null.
- `set` is called once for every setting before the first tick, then each time the player changes one. During a drag of
  a slider, that is on every step.
- `key` and `section` are what players have in their ini, so don't rename them later.

Settings are whole numbers. Keep all text to plain ASCII, because the ini and the menu don't have more. An extension can
keep anything else in its own section of the file at `ini_path`, but then has to read and write it itself.

## What `winmm.dll` offers

These are the fields of `BsimCore`. It stays valid until the game closes.

| Field | Meaning |
|---|---|
| `size` | Size of the struct in this `winmm.dll`. See [versions](#versions-of-the-interface) |
| `loader_version` | Version of `winmm.dll`, for the log. Don't decide anything by it |
| `ini_path` | Full path of `bsrollback.ini` |
| `log` | Writes one line to `bsrollback.log`. Any thread. Start it with the extension's name |
| `hook` | Puts your function in place of one of the game's. Returns 0 if that failed |
| `find_peer` | Whether another player in the lobby has the extension with this id. The game's thread only |
| `lobby_size` | How many players are in the lobby. The game's thread only |

`hook` takes an offset from the start of `game.exe`. The known ones are in
[addresses.h](../src/shared/addresses.h). In this repository, use `HookGame` from [hook.h](../src/shared/hook.h), which
keeps the types. A function of the game can only be hooked once: the second try fails, also if the first one came from
another DLL. Search the source for `HookGame` to see which are taken.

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
2. In `CMakeLists.txt`, add a library for it like `bsim_rollback`, and add its name to both `foreach(dll ...)` lists.
   The second one is for the lint.
3. Give it a version of its own, in a header like
   [rollback_version.h](../src/extensions/rollback/rollback_version.h).
4. If players should get it, add the DLL to `release/make_release.sh` and `release/check_release.sh`.

## Versions of the interface

`winmm.dll` only loads extensions with exactly its own `kBsimInterface`. Otherwise, it leaves them out and says why in
the log.

- **`BsimCore` and `BsimExtension` can grow at the end** without a new number, because they start with their size. An
  older extension keeps working, and fields that it doesn't know count as zero. An extension that uses a newer field of
  `BsimCore` first has to check that `core->size` reaches past it.
- **Everything else needs a new number:** removing, moving or changing a field, giving one another meaning, or any
  change to `BsimSetting`, `BsimPeer` or `BsimConnection`, which have no size.

A new number means that every extension has to be built again, so avoid it if a new field will do.

Any change to the interface has to update this guide in the same commit: the tables, the example and, if it went up, the
number at the top. `tests/extension_guide_test.sh` checks the number and that the example still compiles, but not the
rest.

# Blade Strangers Improvement Mod

BSIM is an unofficial mod for the Steam version of **Blade Strangers** (Windows and Proton). It is not made or
endorsed by the developers or the publisher of the game.

- **Rollback netcode** for online matches between two players with the mod, built on
  [GekkoNet](https://github.com/HeatXD/GekkoNet). Others in the room can watch.
- **Rematches** after room and casual matches, when nobody is watching
- **Score, ping and rollback** on the screen during a match
- **A menu** (F1) for input delay, the rollback limit and other settings, and to see who in the lobby has the mod
- **Controllers** that keep working after you unplug them and plug them in again

[release/README.txt](release/README.txt) is the guide for players, with what has
and hasn't been tested.

**To play, use the
[latest release](https://github.com/CodeEpsilon-5/BladeStrangersImprovementMod/releases/latest).** The
[other releases](https://github.com/CodeEpsilon-5/BladeStrangersImprovementMod/releases) include release candidates,
which are for testing.

**Most of this project was made by AI.** For safety and stability, you are encouraged to review the source and build the
mod yourself. See [Build](#build). Releases are built on GitHub, and you can check that your download is one of them.
See [Verified builds](#verified-builds).

## Verified builds

The release files in this repository are not built on somebody's PC. For each release, GitHub Actions builds them
from the tagged commit with [release.yml](.github/workflows/release.yml), and GitHub signs an
[artifact attestation](https://docs.github.com/en/actions/concepts/security/artifact-attestations) for them: a public
record of the exact file, the repository, the commit and the workflow that made it. All three zips of a release have
one, and so do the two DLLs in the player download.

To check a file, install the [GitHub CLI](https://cli.github.com), sign in with `gh auth login`, and run this in the
folder with the file. Replace the file and the tag with yours:

```sh
gh attestation verify bsim-0.5.0-rollback-0.5.0-rc.1.zip -R CodeEpsilon-5/BladeStrangersImprovementMod --source-ref refs/tags/v0.5.0+v0.5.0-rc.1
```

For a mod that is already installed, use `winmm.dll` or `bsim/bsim_rollback.dll` instead of the zip. If the check fails,
the file isn't the one from that release, so don't use it.

- **It proves** that GitHub built the file from that tag of this repository, and that nobody has changed it since.
- **It doesn't prove** that the code is safe or free of bugs. For that, read the source and the workflow.
- **It doesn't cover** files that you or others build, or copies from before the first release on GitHub.

You don't have to trust GitHub either, because the same source always gives identical files. On Ubuntu 24.04, in the
tagged commit or the source package:

```sh
release/install_toolchain.sh
release/make_release.sh dist
```

For a release candidate, add its number: `release/make_release.sh dist rc.1`.

`dist/SHA256SUMS.txt` should then be the same as the one in the release. Other compiler versions give a working mod,
but not an identical file.

## Versions

The mod is two DLLs, and each has its own version:

- **`winmm.dll`** loads the mod and has everything that also works without rollback. Its version is in
  `src/loader_version.h`.
- **`bsim/bsim_rollback.dll`** is the rollback netcode, as an extension. Its version is in `src/rollback_version.h`.

A release has both, and its tag names both, winmm.dll first: `v0.5.0+v0.5.0`. If only one of them changed, the other is
the same file as before. `src/bsim_extension.h` is the link between them. It has a version of its own, and any two DLLs
with the same one work together. If they don't, or the rollback is missing, the game runs without rollback and the menu
says why.

## Layout

| Path | What |
|---|---|
| `src/main.cpp` | Entry of `winmm.dll`, waits until the game code is ready, starts the rest |
| `src/bsim_extension.h` | The link between `winmm.dll` and its extensions |
| `src/extensions.*` | Loads the rollback and keeps its settings |
| `src/rollback_main.cpp`, `src/rollback_link.*` | Entry of `bsim_rollback.dll`, and its side of the link |
| `src/game_tick.*`, `src/early_start.*` | The game's tick, and the moment before it makes its heaps |
| `src/hook.h` | Hooks a function of the game, from either DLL |
| `src/probe.*` | Count calls to any game function by RVA, with callers and `this` |
| `src/addresses.h` | Known game addresses (RVAs) |
| `src/menu.*` | In-game menu (F1), drawn with Dear ImGui over the finished frame |
| `src/settings.*` | What the menu can change; saved to `bsrollback.ini` |
| `src/lobby.*`, `src/lobby_entry.h` | Who in the Steam lobby has the mod, and in which versions |
| `src/online.*` | Follows the game's online sessions, sends the mod's packets over Steam |
| `src/online_round.*` | Plays a round online with GekkoNet instead of the game's own netcode |
| `src/network_memory.*` | Keeps loads away from memory that network threads use |
| `src/match_session.*` | Who fights and who watches in the current online match |
| `src/late_messages.*` | Prevents a crash of the game when the other player leaves a match just after us |
| `src/spectators.*` | Lets the game send a round with rollback to spectators |
| `src/controllers.*` | Brings a replugged controller back to life |
| `src/rematch.*` | Asks for a rematch after an online match |
| `src/freeze.*` | Logs why the game stopped responding |
| `src/shared_state.*` | Everything the players compare: round ids and checksums, the same on every PC |
| `src/hud_view.h`, `src/match_wins.*` | Score, ping and rollback on the screen |
| `src/stress.*`, `src/synctest.*`, `src/netplay.*` | Offline tests of saving, loading and replaying |
| `src/proxy/` | `winmm.dll` proxy (generated by `tools/gen_winmm_proxy.py`) |
| `.github/workflows/` | Builds on GitHub: `build.yml` checks every push, `release.yml` makes the release files |
| `AGENTS.md` | Instructions for coding agents; `CLAUDE.md` points to it |
| `release/` | What players get, and the script that makes the release files |
| `docs/rematch.md` | How the rematch and the score work |
| `cheat-table/` | A Cheat Engine table for modders, and the script that makes it |
| `LICENSES.txt` | Licenses of the libraries in the DLLs; goes into every download |

The mod used to be called BSRollback. `bsrollback.ini`, `bsrollback.log`, the CMake target, the `bsr` names in the
code and the key that marks players with the mod in a lobby still use the old name, so existing settings keep
working and older versions still see who has the mod.

## Build

The mod needs a 32-bit GCC from [mingw-w64](https://www.mingw-w64.org), CMake, Ninja and Git. Visual Studio can't
build it, because it has assembly for GCC.

**Linux:** on Ubuntu 24.04, `release/install_toolchain.sh` installs everything. On Arch, it's
`sudo pacman -S mingw-w64-gcc cmake ninja git`. Then, in the folder with the source:

```sh
cmake -G Ninja -B build -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

These two commands don't need `sudo`. If CMake says that the mod must be built for 32-bit x86, delete the `build` folder
and run both again, because the folder remembers the compiler of its first run. If you used `sudo` before, delete it
with `sudo rm -rf build`.

**Windows:** use Ubuntu in [WSL](https://learn.microsoft.com/windows/wsl/install). Run this in PowerShell, and restart
if it asks you to:

```powershell
wsl --install -d Ubuntu-24.04
```

Then open Ubuntu from the Start menu, get the source there, in your Linux home folder, with
`git clone https://github.com/CodeEpsilon-5/BladeStrangersImprovementMod.git`, and follow the steps for Linux
above. `explorer.exe build` opens the folder with the result in Windows.

It should also build with the 32-bit GCC of [MSYS2](https://www.msys2.org) on Windows itself.
[build.yml](.github/workflows/build.yml) does that on every push, so its latest run shows whether it works. A mod built
that way hasn't been tried in the game.

Output: `build/winmm.dll` and `build/bsim/bsim_rollback.dll`. Copy `winmm.dll` and the `bsim` folder with the other DLL
next to `game.exe`. On Proton, set the launch
option `WINEDLLOVERRIDES="winmm=n,b" %command%`.

A normal build has test keys (F3 to F9, listed in the menu's Tests tab), probes and slow self-checks.
`-DBSR_TESTS=OFF` leaves them out. `release/make_release.sh <folder>` makes the player download that way,
together with its source package and the debug symbols for reading crash logs.

The tests in `tests/` run on Linux, outside the game. `spectators_test.sh` and `loader_test.sh` also need a
decrypted copy of `game.exe`, which isn't included.

`tools/lint.py` checks `src/` with stricter compiler warnings and clang-tidy, and fails if it finds anything.
The rules are in `.clang-tidy`. Don't silence a warning without asking first.

## Cheat Engine table

[BladeStrangers.CT](cheat-table/BladeStrangers.CT) is for modders who want to study the game. It has the known
addresses, functions and structures of the current Steam version, and the colors show which ones have been confirmed in
the running game. The mod doesn't need it, and it isn't in the player download. The table itself hasn't been tried in
[Cheat Engine](https://www.cheatengine.org) yet. Only change values offline, because in an online match they put the
two games out of step.

To change the table, edit [build_table.py](cheat-table/build_table.py) and run it with Python 3.9 or newer.

## Contributing

Send patch files, for example made with `git format-patch`, to `bsim@codeepsilon5.moe` by e-mail or to
`@codeepsilon5` on Discord. By sending a patch, you agree that it comes under the same license as the project:
GPLv3 with the additional permission in [LICENSE-EXCEPTION.txt](LICENSE-EXCEPTION.txt).

## License

Copyright (C) 2026 CodeEpsilon-5.

BSIM is free software: you can redistribute it and modify it under the terms of the GNU General Public
License, version 3, as published by the Free Software Foundation. It comes without any warranty. See
[LICENSE](LICENSE). An additional permission lets you combine it with Blade Strangers and share the result: see
[LICENSE-EXCEPTION.txt](LICENSE-EXCEPTION.txt). The libraries keep their own licenses.

## Credits

Built into the DLLs. Their notices and license texts are in [LICENSES.txt](LICENSES.txt), which has to
come with every copy of the mod:

- [GekkoNet](https://github.com/HeatXD/GekkoNet) (BSD-2-Clause), with
  [zpp::bits](https://github.com/eyalz800/zpp_bits) (MIT)
- [MinHook](https://github.com/TsudaKageyu/minhook) (BSD-2-Clause)
- [Dear ImGui](https://github.com/ocornut/imgui) (MIT), with parts of [stb](https://github.com/nothings/stb) and
  the Proggy fonts (MIT)
- The [mingw-w64](https://www.mingw-w64.org) and GCC runtimes, when built with them

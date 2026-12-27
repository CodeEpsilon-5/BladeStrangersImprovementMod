# Instructions for coding agents

BSIM is a `winmm.dll`, and extensions that it loads from `bsim/extensions/`, such as `bsim_rollback.dll`. It adds rollback
netcode and other improvements to Blade Strangers, a 32-bit Windows game that we have no source for.
[README.md](README.md) has the source layout, the build steps for each system and how to contribute. This file has what
is easy to get wrong.

## Rules

- **Never silence a compiler, lint or clang-tidy warning without the maintainer's explicit permission.** That includes
  `NOLINT`, pragmas, compiler flags and `.clang-tidy`, for one line or for everything. Ask each time, and show the line,
  the warning and the reason. Permission for one line covers only that line.
- **Use descriptive names.** The only short ones allowed are what clang-tidy's `readability-identifier-length` accepts
  by default: `i`, `j`, `k` and `_` as loop counters, `e` for exceptions, and `n` as a parameter.
- **Use trailing return types:** `auto Find(int id) -> Player*`. `void` functions stay as they are.
- **Turn addresses into pointers only with `AsPointer` in `src/shared/pointer.h`.** Game addresses are offsets from the
  start of `game.exe`. They go in `src/shared/addresses.h`, and `Rva()` turns them into real ones, because the game moves
  on each start.
- **Don't add anything from the game to the repository:** no part of `game.exe`, decrypted or not, and no assets.
- **Put each file with the DLL it belongs to:** `src/loader/` for `winmm.dll`, `src/extensions/<name>/` for an extension.
  They only know each other through `src/shared/bsim_extension.h` and never include each other's headers. A file goes in
  `src/shared/` only if more than one DLL needs it, and it keeps no state that they would have to share.
- **Keep [docs/extensions.md](docs/extensions.md) up to date.** It is the guide for authors of extensions. A change to
  `bsim_extension.h`, or to how `winmm.dll` loads extensions or uses what they offer, updates it in the same commit.
  That includes the table of what works now and what is only planned.
- Keep changes small, and keep cleanups apart from changes in behavior.
- Say what you tested and what you didn't. A successful build or test doesn't show that something works in the game.

## Build and test

On Ubuntu 24.04 or WSL, from the root of the repository:

```sh
release/install_toolchain.sh  # once; uses sudo
cmake -G Ninja -B build -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake -DCMAKE_BUILD_TYPE=Release
cmake --build build
cmake -G Ninja -B build-release -DCMAKE_TOOLCHAIN_FILE=cmake/mingw-i686.cmake -DCMAKE_BUILD_TYPE=Release -DBSR_TESTS=OFF
cmake --build build-release
```

Check both builds. The second one is what players get, without the test keys, probes and slow self-checks.

The tests run on Linux, without the game. They need `g++`, and the ones with `-m32` also need `g++-multilib`:

```sh
tests/online_round_test.sh  # two simulated PCs play rounds over a bad connection; needs the build folder
FOLDERS="-Isrc/shared -Isrc/loader -Isrc/extensions/rollback -Isrc/extensions/training"
for name in box_data copy_around driver_answers extension_file frame_meter frame_times gpu_objects joystick_slots lobby_entry lock_state page_store released_versions rematch_vote sound_refs; do
    g++ -std=c++20 -O1 $FOLDERS tests/${name}_test.cpp -o /tmp/bsim_test && /tmp/bsim_test || echo "FAILED: $name"
done
g++ -m32 -std=c++20 $FOLDERS tests/network_memory_test.cpp src/extensions/rollback/network_memory.cpp -o /tmp/bsim_test &&
    /tmp/bsim_test
g++ -m32 -std=c++20 $FOLDERS tests/shared_state_test.cpp src/extensions/rollback/shared_state.cpp -o /tmp/bsim_test &&
    /tmp/bsim_test
g++ -std=c++20 -Isrc/shared tests/replay_file_test.cpp src/shared/replay_file.cpp -o /tmp/bsim_test && /tmp/bsim_test
g++ -std=c++20 -Isrc/extensions/display tests/window_place_test.cpp -o /tmp/bsim_test && /tmp/bsim_test
tests/extension_guide_test.sh  # the example in docs/extensions.md still compiles; needs mingw-w64
```

`tests/spectators_test.sh` and `tests/loader_test.sh` need a decrypted `game.exe`, which most people don't have. Say so
if you skip them. The second one loads all the DLLs under Wine, and also needs Xvfb. Run it after changes to what happens
at the start, to the link between the DLLs, or to the menu. `tests/hud_preview.cpp`, `tests/rematch_preview.cpp` and
`tests/update_preview.cpp` draw parts of the screen to a file. `tests/download_test.sh` downloads from GitHub and from a
hostile local server under Wine. Run it after changes to `src/loader/download.cpp`.

`tools/lint.py` checks the `.cpp` files in `src/` that you name, or all of them. It needs clang-tidy 19 or later. Ubuntu
24.04 has an older one, but `pip install clang-tidy` in a virtual environment gives a new one; name it in `CLANG_TIDY`.
The lint still finds many older style problems, so it fails even without your change. Compare the two, and add no new
ones.

Changes to saving, loading, the online round or the network need a real match between two PCs before a release. Only a
person can do that. Ask for `bsrollback.log` from both PCs, and look for `desync`, `SAME` and `slow:` in them.

## What must stay the same on both PCs

With rollback, each PC runs the fight itself and goes back to correct it when the other player's inputs arrive. One
difference between the two is a desync.

- Code that runs in a game tick must do the same thing every time that tick is replayed. The clock, unsaved memory,
  the graphics card and the network must not change the fight.
- The game has two random number generators. B (`kRngB`) decides the fight, and A is for effects and menus. Never draw
  from B for the mod's own use.
- Never hash or send an address, because each PC has the game and its heaps somewhere else. The first 4 bytes of a C++
  object with virtual functions are one. `src/extensions/rollback/shared_state.h` holds what the players compare, and
  its test checks this.
- A load turns back the game's memory, but not the mod's own variables, sounds that already play, objects on the
  graphics card, or memory that other threads use. `sounds.*`, `voices.*`, `graphics.*`, `textures.*` and
  `network_memory.*` deal with those.
- Other threads keep running during a save or load, and the network thread can end the match at any moment. Read shared
  state once and use that copy. Asking twice in a row can give two answers.
- A tick with a rollback has 16.7 ms for everything, also on a slow laptop. Don't allocate or log in that path without
  need. [docs/performance.md](docs/performance.md) has the targets, down to the game's minimum system requirements, and
  what was measured. Add to it when a new version was played.

## Compatibility between versions

There are ten numbers. Raise only the ones that a change needs:

| Number | Where | Raise it when |
|---|---|---|
| `kLoaderVersion` | `src/loader/loader_version.h` | a release changes `winmm.dll` |
| `kRollbackVersion` | `src/extensions/rollback/rollback_version.h` | a release changes `bsim_rollback.dll` |
| `kDisplayVersion` | `src/extensions/display/display_version.h` | a release changes `bsim_display.dll` |
| `kDrawingVersion` | `src/extensions/drawing/drawing_version.h` | a release changes `bsim_drawing.dll` |
| `kTrainingVersion` | `src/extensions/training/training_version.h` | a release changes `bsim_training.dll` |
| `kRecorderVersion` | `src/extensions/recorder/recorder_version.h` | a release changes `bsim_recorder.dll` |
| `kViewerVersion` | `src/extensions/viewer/viewer_version.h` | a release changes `bsim_viewer.dll` |
| `kBsimInterface` | `src/shared/bsim_extension.h` | extensions have to be changed or built again. New fields at the end of `BsimDeclaration`, `BsimCore` or `BsimExtension` don't need it |
| `kProtocol` | `src/extensions/rollback/rollback_version.h` | two players can't use rollback together any more |
| `kRematchProtocol` | `src/loader/loader_version.h` | the messages about rematches change |

A change to the compiler, the build options or `src/shared/log.cpp` changes all DLLs, so raise all their versions. For the
rest of `src/shared/`, `CMakeLists.txt` and the includes say which DLLs have a file. The release workflow stops if a DLL
changed but kept its version.

Two players can only use rollback together if `kProtocol` is the same for both. Raise it whenever the network messages
change, also through an update of GekkoNet, or anything that changes how the fight plays out. That includes what goes
into the round id and the checksum. Don't raise it for anything else, because it separates players who haven't updated.

Up to 0.4.9 there was one number for rollback and rematches. `src/loader/lobby_entry.h` says how both kinds of versions
see each other, and `tests/lobby_entry_test.cpp` checks it.

`BSRollback`, the mod's old name, is still in the `bsr` names, the settings and log files, and the key that marks
players with the mod in a lobby. Don't rename those: existing settings and older versions depend on them.

## Releases

Only the maintainer makes releases. Don't push tags or publish anything unless they ask for it.

1. The versions are in `src/loader/loader_version.h` and in `<name>_version.h` of each extension. They don't say "rc":
   only the tag does. `EXTENSIONS` in `release/make_release.sh` lists the extensions that a release has.
2. `release/NOTES.md` and `release/README.txt` say what has been played and what hasn't. Never claim a test that nobody
   did. Candidates and the final release share these texts, so don't write anything that is only true for one of them.
   What is only for candidates goes in the marked part of `NOTES.md`.
3. Each version starts as a release candidate, with a tag like `v0.6.1+v0.5.2-rc.1`: winmm.dll first, then the rollback.
   After a fix, the next one is `-rc.2`, with the same versions.
4. When a candidate was played without problems, update the texts and tag the final release without the suffix:
   `v0.6.1+v0.5.2`. Its DLLs have to be the same files as in the last candidate, so change nothing that ends up in them.

Each tag starts `.github/workflows/release.yml`. It builds twice, stops if the files differ, checks them with
`release/check_release.sh`, signs them with a GitHub artifact attestation and makes a draft release. For a candidate,
the draft is marked as a pre-release. A person publishes it. After that, the tag can't be used again.

The mod of every player reads `versions.txt` from the latest release. Don't change its name or format, or players with older
versions don't hear about new ones. Never use anything but version numbers from it: it comes from the network.

The same source has to give identical files. `release/make_release.sh <folder>` makes them locally, so run it into two
folders and compare them with `diff -r`. Don't put dates, paths or random values into the build. A new file or folder at
the top level, in `docs/` or in `tools/` has to be added to that script, or the source package won't have it.

## Contributions

Collaborators on the repository use a branch and a pull request into `main`. Everyone else sends patch files, for example
from `git format-patch`, to the address in [README.md](README.md). Only the maintainer merges into `main`, so don't push
to it for anyone else.

All contributions come under GPLv3 with the additional permission in [LICENSE-EXCEPTION.txt](LICENSE-EXCEPTION.txt).
Don't copy code from a project without a compatible license, including other mods for this game. New libraries need their
license in `LICENSES.txt`.

Some comments in the source mention `docs/findings.md`. That file isn't published.

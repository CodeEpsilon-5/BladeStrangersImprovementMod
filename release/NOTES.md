# Blade Strangers Improvement Mod (BSIM) @VERSION@, rollback @ROLLBACK@
<!-- candidate

**This is a release candidate, for testing.** If you just want to play, use the
[latest release](https://github.com/CodeEpsilon-5/BladeStrangersImprovementMod/releases/latest). If you test this one,
please send the logs of both players when something goes wrong. README.txt says how.
candidate -->

An unofficial mod for Blade Strangers on Steam.

- Rollback in online matches when both fighters have the mod, also in bigger rooms and with spectators
- Rematches after room and casual matches, when nobody is watching
- Score, ping and rollback on the screen
- A menu (F1) for input delay, rollback limit and who in the lobby has the mod
- Controllers keep working after you unplug them and plug them in again

New since 0.5.0:

- The mod now loads every extension in the `bsim\extensions` folder, and can switch them on and off in the menu
- The rollback is one of them, so `bsim_rollback.dll` is now in that folder too
- A message when the game starts if the rollback is missing or blocked, for example by an antivirus program
- `bsrollback.log` names files that the game couldn't read, and fighters whose hitbox data is damaged
- A fix for a crash after an online match, on the way back to the room. It was seen once with a 0.5.0 candidate, and all
  earlier versions with rollback can have it. The fix hasn't been played yet

It works with 0.4.3 and later: players with different versions can still use rollback together.

**This is an early version.** It hasn't been played online yet. Version 0.5.0 was, between a Steam Deck and a Linux PC:
three matches (seven rounds) with rollback at a ping of about 40 ms, without a desync or a crash. On Windows, 0.4.8 was
the last version played. The game is slow on the Steam Deck, also without the mod: about 45 frames per second in
training mode. Slower PCs may stutter during rollbacks. AMD graphics on Windows, a ping of much more than 100 ms and
ranked are untested. Expect problems, and see README.txt for how to report them.

**Known issues,** both seen once with 0.5.0:

- On a Windows PC, the game crashed as it started. An antivirus program may have blocked a part of the mod, but
  that isn't certain. README.txt says what to do then.
- On another Linux PC, the game crashed at the start of a round, before rollback began. The likely cause is a damaged
  game file, because Steam then replaced files there. If this happens to you, let Steam verify the game's files.

Most of this project was made by AI. For safety and stability, you are encouraged to review the source and build
the mod yourself.

Install: put everything from the zip next to `game.exe`, with the `bsim` folder. On Linux, also set the launch option
`WINEDLLOVERRIDES="winmm=n,b" %command%`.

| File | What |
|---|---|
| `@NAME@.zip` | The mod. This is all you need to play |
| `@NAME@-source.zip` | Its source code, with the libraries (GPLv3) |
| `@NAME@-symbols.zip` | Debug symbols, only for reading crash logs |

The first lines of `bsrollback.log` have the SHA-256 of both DLLs, which shows the release that somebody played:

| DLL | SHA-256 |
|---|---|
| `winmm.dll` | `@WINMM_HASH@` |
| `bsim_rollback.dll` | `@ROLLBACK_HASH@` |

These files were built on GitHub from the tagged commit. To check that yours is one of them, with the
[GitHub CLI](https://cli.github.com):

```sh
gh attestation verify @NAME@.zip -R CodeEpsilon-5/BladeStrangersImprovementMod --source-ref refs/tags/@TAG@
```

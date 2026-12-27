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
- Hitboxes, a frame meter, pausing and saving in training mode
- Replays of versus matches, where you can take over a fighter
- More sizes for the window, a borderless window, and a choice of monitor
- A message when the game starts if there is a newer version. It never installs anything, and the menu can switch it off

New since 0.5.0:

- The mod now loads every extension in the `bsim\extensions` folder, and can switch them on and off in the menu
- The rollback is one of them, so `bsim_rollback.dll` is now in that folder too
- `bsim_training.dll`: hitboxes, a frame meter, and saving, loading, pausing and stepping. Offline only
- `bsim_recorder.dll` writes local versus matches to `bsim\replays`. Online matches too, if you switch that on in the
  menu
- `bsim_viewer.dll` plays those replays (F2 for the newest), moves through them, and lets you take over a fighter
- `bsim_display.dll`: the size, frame and monitor of the window
- `bsim_drawing.dll`: less waiting for the graphics driver, which can make the game faster
- The menu's window can be resized, and its tabs scroll if they don't fit
- A message when the game starts if the rollback is missing or blocked, for example by an antivirus program
- `bsrollback.log` names files that the game couldn't read, and fighters whose hitbox data is damaged
- A fix for a crash after an online match, on the way back to the room. See the known issues

It works with 0.4.3 and later: players with different versions can still use rollback together.

**This is an early version.** A candidate of 0.6.1 was played online for four rounds between a Windows PC and a Linux
PC, at a ping of about 400 ms, without a desync or a crash. The match was sluggish, because the game has to wait at such
a ping. No setting makes that smooth. Version 0.5.0 was played more: seven rounds between a Steam Deck and a Linux PC at
a ping of about 40 ms, without a desync or a crash, and 14 rounds on a Windows PC at about 45 ms, which ended with the
crash on the way back to the room. The game is slow on the Steam Deck, also without the mod: about 45 frames per second
in training mode. Slower PCs may stutter during rollbacks. AMD graphics on Windows and ranked are untested. Expect
problems, and see README.txt for how to report them.

**Known issues:**

- The game can crash after an online match, on the way back to the room. It doesn't happen every time: we saw it once,
  with a 0.5.0 candidate on Windows, and all earlier versions with rollback can have it. This version has a fix. The
  crash hasn't come back since, but the fix has had little testing. If it still happens to you, please send the logs of
  both players.
- Recording online matches is experimental, and off unless you switch it on. It worked in two matches between two PCs,
  one of them a rematch. It hasn't been tried with spectators.
- A replay once didn't start while the game showed "Unlocked New Plate". Close that box first.
- With 0.5.0 on a Windows PC, the two games differed at the start of one round out of 14, during the intro. The cause
  isn't known.
- With 0.5.0 on a Windows PC, the game crashed once as it started. An antivirus program may have blocked a part of the
  mod, but that isn't certain. README.txt says what to do then.
- With 0.5.0 on another Linux PC, the game crashed once at the start of a round, before rollback began. The likely cause
  is a damaged game file, because Steam then replaced files there. If this happens to you, let Steam verify the game's
  files.

Most of this project was made by AI. For safety and stability, you are encouraged to review the source and build
the mod yourself.

Install: put everything from the zip next to `game.exe`, with the `bsim` folder. On Linux, also set the launch option
`WINEDLLOVERRIDES="winmm=n,b" %command%`.

| File | What |
|---|---|
| `@NAME@.zip` | The mod. This is all you need to play |
| `@NAME@-source.zip` | Its source code, with the libraries (GPLv3) |
| `@NAME@-symbols.zip` | Debug symbols, only for reading crash logs |

The first lines of `bsrollback.log` have the SHA-256 of the DLLs, which shows the release that somebody played:

| DLL | Version | SHA-256 |
|---|---|---|
@DLLS@

These files were built on GitHub from the tagged commit. To check that yours is one of them, with the
[GitHub CLI](https://cli.github.com):

```sh
gh attestation verify @NAME@.zip -R CodeEpsilon-5/BladeStrangersImprovementMod --source-ref refs/tags/@TAG@
```

# Blade Strangers Improvement Mod (BSIM) 0.4.8

An unofficial mod for Blade Strangers on Steam.

- Rollback in online matches when both fighters have the mod, also in bigger rooms and with spectators
- Rematches after room and casual matches, when nobody is watching
- Score, ping and rollback on the screen
- A menu (F1) for input delay, rollback limit and who in the lobby has the mod
- Controllers keep working after you unplug them and plug them in again

New since 0.4.7:

- A fix for sound data that stayed in memory after rollbacks, and could freeze the game in a very long session
- Less work in each rollback on Windows: about 4 ms on average instead of 5 to 6 ms on the same PC

It works with 0.4.3 and later: players with different versions can still use rollback together.

**This is an early version.** It was played online between a Windows PC and a Linux PC: three matches (six rounds) with
rollback, two of them rematches, at a ping of about 90 to 100 ms, without a desync. The game crashed once on the Windows
PC after the last match (see below). Slower PCs may stutter during rollbacks. AMD graphics, a ping well above 100 ms,
ranked and the Steam Deck are untested. Expect problems, and see README.txt for how to report them.

**Known issue:** the game can crash right after a match, when both players leave at almost the same time. The cause is in
the game's own network code, and earlier versions of the mod can crash there too. A fix is planned for a later version.

Most of this project was made by AI. For safety and stability, you are encouraged to review the source and build
the mod yourself.

Install: put `winmm.dll` and `bsrollback.ini` next to `game.exe`. On Linux, also set the launch option
`WINEDLLOVERRIDES="winmm=n,b" %command%`.

| File | What |
|---|---|
| `bsim-0.4.8.zip` | The mod. This is all you need to play |
| `bsim-0.4.8-source.zip` | Its source code, with the libraries (GPLv3) |
| `bsim-0.4.8-symbols.zip` | Debug symbols, only for reading crash logs |

These files were built on GitHub from the tagged commit. To check that yours is one of them, with the
[GitHub CLI](https://cli.github.com):

```sh
gh attestation verify bsim-0.4.8.zip -R CodeEpsilon-5/BladeStrangersImprovementMod --source-ref refs/tags/v0.4.8
```

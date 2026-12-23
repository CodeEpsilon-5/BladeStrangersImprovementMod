# Blade Strangers Improvement Mod (BSIM) 0.5.0, rollback 0.5.0

An unofficial mod for Blade Strangers on Steam.

- Rollback in online matches when both fighters have the mod, also in bigger rooms and with spectators
- Rematches after room and casual matches, when nobody is watching
- Score, ping and rollback on the screen
- A menu (F1) for input delay, rollback limit and who in the lobby has the mod
- Controllers keep working after you unplug them and plug them in again

New since 0.4.8:

- The rollback is now a DLL of its own, `bsim_rollback.dll` in the `bsim` folder, with its own version. `winmm.dll`
  loads it. This makes room for other extensions later
- The menu shows both versions, and whose rollback works together with yours
- A fix for a crash of the game right after a match, when both players left at almost the same time. The bug is in the
  game itself, so earlier versions of the mod can crash there too

It works with 0.4.3 and later: players with different versions can still use rollback together.

**This version hasn't been played yet, so use
[0.4.8](https://github.com/CodeEpsilon-5/BladeStrangersImprovementMod/releases/tag/v0.4.8) unless you want to help test
it.** Version 0.4.8 was played online between a Windows PC and a Linux PC at a ping of about 95 ms: six rounds with
rollback and two rematches, without a desync. After the last match, the game crashed on the Windows PC, which this
version should fix. Slower PCs may stutter during rollbacks. AMD graphics, a ping of much more than 100 ms, ranked and
the Steam Deck are untested. Expect problems, and see README.txt for how to report them.

Most of this project was made by AI. For safety and stability, you are encouraged to review the source and build
the mod yourself.

Install: put everything from the zip next to `game.exe`, with the `bsim` folder. On Linux, also set the launch option
`WINEDLLOVERRIDES="winmm=n,b" %command%`.

| File | What |
|---|---|
| `bsim-0.5.0-rollback-0.5.0.zip` | The mod. This is all you need to play |
| `bsim-0.5.0-rollback-0.5.0-source.zip` | Its source code, with the libraries (GPLv3) |
| `bsim-0.5.0-rollback-0.5.0-symbols.zip` | Debug symbols, only for reading crash logs |

These files were built on GitHub from the tagged commit. To check that yours is one of them, with the
[GitHub CLI](https://cli.github.com):

```sh
gh attestation verify bsim-0.5.0-rollback-0.5.0.zip -R CodeEpsilon-5/BladeStrangersImprovementMod --source-ref refs/tags/v0.5.0+v0.5.0
```

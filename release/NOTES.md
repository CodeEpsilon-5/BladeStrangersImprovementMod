# Blade Strangers Improvement Mod (BSIM) 0.4.7

An unofficial mod for Blade Strangers on Steam.

- Rollback in online matches when both fighters have the mod, also in bigger rooms and with spectators
- Rematches after room and casual matches, when nobody is watching
- Score, ping and rollback on the screen
- A menu (F1) for input delay, rollback limit and who in the lobby has the mod
- Controllers keep working after you unplug them and plug them in again

New since 0.4.5:

- Less work in each rollback, mostly on Windows
- A fix for a crash that could happen, very rarely, if a match ended while the score was being drawn
- Tidier source code

It works with 0.4.3 and later: players with different versions can still use rollback together.

**This is an early version.** It was played online between a Windows PC and a Linux PC: six rounds with rollback and a
rematch, at a ping of about 90 to 100 ms, without a desync or a crash. Slower PCs may stutter during rollbacks: on that
Windows PC, the slowest frame took 16.9 ms, just over the 16.7 ms it had. AMD graphics, a ping well above 100 ms, ranked
and the Steam Deck are untested. Expect problems, and see README.txt for how to report them.

**Known issue:** the mod can keep some sound data in memory after rollbacks, so the game could freeze in a very long
session. Restart the game now and then to avoid it. A fix is planned for 0.4.8.

Most of this project was made by AI. For safety and stability, you are encouraged to review the source and build
the mod yourself.

Install: put `winmm.dll` and `bsrollback.ini` next to `game.exe`. On Linux, also set the launch option
`WINEDLLOVERRIDES="winmm=n,b" %command%`.

| File | What |
|---|---|
| `bsim-0.4.7.zip` | The mod. This is all you need to play |
| `bsim-0.4.7-source.zip` | Its source code, with the libraries (GPLv3) |
| `bsim-0.4.7-symbols.zip` | Debug symbols, only for reading crash logs |

These files were built on GitHub from the tagged commit. To check that yours is one of them, with the
[GitHub CLI](https://cli.github.com):

```sh
gh attestation verify bsim-0.4.7.zip -R CodeEpsilon-5/BladeStrangersImprovementMod --source-ref refs/tags/v0.4.7
```

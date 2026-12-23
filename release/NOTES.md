# Blade Strangers Improvement Mod (BSIM) 0.4.4

The first public version of this unofficial mod for Blade Strangers on Steam.

- Rollback in online matches when both fighters have the mod, also in bigger rooms and with spectators
- Rematches after room and casual matches, when nobody is watching
- Score, ping and rollback on the screen
- A menu (F1) for input delay, rollback limit and who in the lobby has the mod
- Controllers keep working after you unplug them and plug them in again

**This is an early version.** Version 0.4.3 was played online between a Windows PC and a Linux PC: six rounds with
rollback, without a desync or a crash. Since then only the rematch question has changed. Slower PCs may
stutter during rollbacks: on that Windows PC, the slowest frame took 16.0 of the 16.7 ms it had. AMD graphics, a ping of
100 ms or more, ranked and the Steam Deck are untested. Expect problems, and see README.txt for how to report them.

Most of this project was made by AI. For safety and stability, you are encouraged to review the source and build
the mod yourself.

Install: put `winmm.dll` and `bsrollback.ini` next to `game.exe`. On Linux, also set the launch option
`WINEDLLOVERRIDES="winmm=n,b" %command%`.

| File | What |
|---|---|
| `bsim-0.4.4.zip` | The mod. This is all you need to play |
| `bsim-0.4.4-source.zip` | Its source code, with the libraries (GPLv3) |
| `bsim-0.4.4-symbols.zip` | Debug symbols, only for reading crash logs |

These files were built on GitHub from the tagged commit. To check that yours is one of them, with the
[GitHub CLI](https://cli.github.com):

```sh
gh attestation verify bsim-0.4.4.zip -R OWNER/REPOSITORY --source-ref refs/tags/v0.4.4
```

# BSRollback 0.4.0

The first public version of an unofficial rollback netcode mod for Blade Strangers on Steam.

- Rollback in online matches when both fighters have the mod, also in bigger rooms and with spectators
- Rematches after room and casual matches, when nobody is watching
- Score, ping and rollback on the screen
- A menu (F1) for input delay, rollback limit and who in the lobby has the mod
- Controllers keep working after you unplug them and plug them in again

**This version has not been played in a real match yet.** The last test build that was had five rounds between
three players, without a desync or a crash. Windows, AMD and Intel graphics, slower PCs, a ping of 100 ms or
more, ranked and the Steam Deck are untested. Expect problems, and see README.txt for how to report them.

Most of this project was made by AI. For safety and stability, you are encouraged to review the source and build
the mod yourself.

Install: put `winmm.dll` and `bsrollback.ini` next to `game.exe`. On Linux, also set the launch option
`WINEDLLOVERRIDES="winmm=n,b" %command%`.

| File | What |
|---|---|
| `bsrollback-0.4.0.zip` | The mod. This is all you need to play |
| `bsrollback-0.4.0-source.zip` | Its source code, with the libraries (GPLv3) |
| `bsrollback-0.4.0-symbols.zip` | Debug symbols, only for reading crash logs |

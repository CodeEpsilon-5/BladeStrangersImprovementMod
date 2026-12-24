# Training mode

`bsim_training.dll` (`src/extensions/training/`) shows hitboxes and a frame meter, and can save, load, pause and step a
fight. Offline only (`kOffline`), and by default only in training mode and in [replays](replays.md).

| Key | What |
|---|---|
| Insert, Delete | Save the moment, go back to it (needs the rollback extension, same round only) |
| Home | Pause, and go on |
| End | One frame ahead, also pauses (hold it to go on) |
| Page Up, Page Down | Hitboxes, frame meter |

## Hitboxes

They aren't read from the fighters, but from the lists that the game itself compares in a tick: `kCompareBoxes` and the
addresses after it in `src/shared/addresses.h`. The lists are empty again right after that, so they are copied in a hook
in front of it. An object that stands still, for example in hitstop, adds nothing to them. Its last boxes stay on the
screen.

## Frame meter

One column per frame, and one row per fighter. Ticks of hitstop aren't frames, and are left out unless the setting is on
(darker cells). The freeze of a super move always shows, in pale cells, and doesn't count as frames either: **Startup**
of a super is counted after its last freeze. If nothing changes for more than 12 frames, the rest is left out, with a
gap. The number at the end of a stretch is its real length.

- **Startup** is the first frame that can hit, counted from 1. A projectile counts for the move that it came from.
- **Advantage** is how many frames earlier a fighter could act again than the other one, after the last hit or block.
- A white line at the top of a cell: nothing there can be hit. A red line at the bottom: a projectile can hit.

What a fighter does comes from `kFighterAction`:

| Action | What |
|---|---|
| below 33 | Free: standing, walking, crouching, jumping, landing |
| 33 to 353 | Attacks |
| 354, 355 | Guard up, but nothing blocked |
| 356 to 358 | Blocking. Only 357 was seen |
| 359 and up | Hit (359, 360, 384), knocked down (394), getting up (396) |

Seen in recorded fights and in tests with a few characters, so an action of another one may be in the wrong group. A
jump counts as free, although a fighter can't block there.

The freeze of a super move is one of `kStopTimers` above 0, in at least one of the fighters. The one who does the super
can go on moving meanwhile.

The overlay is drawn with Dear ImGui, in the font of the menu. The DLL has its own copy of it, apart from the menu's.

A pause leaves out the ticks, but the game goes on reading the buttons, and a press only counts in the frame it was read
in. So `MissedPresses` collects them during the pause and gives them to the next tick, if the button is still down then.

A pause holds back only the first tick of each frame. The viewer of replays runs many of them in one frame to get to
another moment, and that works during a pause too. After such a jump the frame meter starts over.

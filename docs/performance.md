# Performance: what we aim for, and what we measured

For maintainers and authors of extensions. Targets are what we want. Only the tables under
[Measured](#measured) are results.

## The slowest PC we aim for

These are the game's minimum system requirements, from its
[Steam page](https://store.steampowered.com/app/565170/Blade_Strangers/):

| Part | Minimum |
|---|---|
| System | Windows 7, 8.1 or 10 |
| Processor | Intel Core Duo, 2.0 GHz |
| Memory | 4 GB |
| Graphics | OpenGL 3.1 |
| DirectX | 9.0c |
| Storage | 4 GB |
| Sound | DirectSound |

The target is that a match with rollback plays smoothly on such a PC. **We don't reach that, and may never.** It has not
been tested on anything close to it either. The target is there so that we know which direction is right, and so that
slow PCs count when a change makes something slower.

Two parts can't be reached at all:

- **32-bit Windows.** The game reserves almost 1.4 GB for its heaps and the rollback needs about 200 MB more, which
  doesn't fit in the 2 GB that a program has there. A Core Duo can only run 32-bit Windows, so the slowest processor that
  can work is a 64-bit one of that time, like a Core 2 Duo at 2.0 GHz.
- **Windows before 10.** Steam itself [needs a 64-bit
  Windows 10](https://www.pcgamer.com/gaming-industry/steam-announces-end-of-support-for-windows-10-32-bit-saying-only-0-01-percent-of-pcs-are-still-running-it)
  or later.

## Targets

The game runs 60 ticks per second. Each frame has **16.7 ms** for the game's tick, the mod and drawing together.

| What | Target |
|---|---|
| Any frame, also with the longest rollback | Under 16.7 ms on every PC that runs the game smoothly without the mod |
| A tick with a rollback, on our Linux test PC | About 2 ms, so that a PC at the minimum could keep up |
| An extension, for each tick | Under 0.1 ms on a fast PC. Hooks inside the tick count again for every replayed tick, `around_tick` counts once |
| Memory for the rollback | No more than now, about 200 MB |
| Processor | Nothing newer than SSE3, which a Core Duo has |
| Graphics | Nothing newer than OpenGL 3.1 |

The 2 ms are an estimate. In PassMark's single-thread test, our Linux test PC is about 4 times faster than a Core 2 Duo
and 5 times faster than a Core Duo, both at 2.0 GHz. There, the game alone would need about 6 ms per frame, which leaves
about 10 ms for a rollback. Memory-heavy work can differ more than that.

A rollback can replay more ticks than the limit of 7 in the menu. That limit is for how far the game runs ahead of the
other player's inputs. Only every few ticks are saved, so going back starts from the save before the wrong tick, and the
ticks in between run again too. The longest rollbacks in our logs replayed 15 or 16 ticks.

## Measured

Time per tick in online matches, for the game's tick and the rollback together. Drawing isn't included. The averages are
the lowest and highest of all rounds.

| Version | PC | Ping | Average, all ticks | Average with a rollback | Slowest |
|---|---|---|---|---|---|
| 0.4.3 | Windows, Intel graphics | 30 to 40 ms | 1.6 to 1.7 ms | 7.2 to 7.9 ms | 16.0 ms |
| 0.4.5 | Windows, Intel graphics | 30 to 40 ms | 1.5 to 1.7 ms | 7.5 to 10.9 ms | 16.9 ms |
| 0.4.7 | Windows, NVIDIA graphics | 90 to 100 ms | 1.3 to 1.5 ms | 5.1 to 5.9 ms | 16.9 ms |
| 0.4.8 | Windows, NVIDIA graphics | 90 to 100 ms | 1.2 to 1.3 ms | 3.8 to 4.3 ms | 8.3 ms |
| 0.5.0 | Steam Deck, limited to 8 W | about 40 ms | 1.4 ms | 3.5 to 6.2 ms (only 8 rollbacks) | 6.9 ms |
| 0.5.0 | Steam Deck, limited to 15 W | about 40 ms | 1.3 to 1.4 ms | 4.0 to 5.1 ms (only 8 rollbacks) | 5.8 ms |
| 0.5.0 | Windows, NVIDIA graphics | 40 to 50 ms | 1.4 to 2.0 ms | 4.2 to 4.8 ms | 13.9 ms |
| 0.6.1 candidate | Windows, NVIDIA graphics | about 400 ms | 1.0 ms | 5.1 to 5.3 ms | 10.7 ms |
| 0.4.3 | Linux, NVIDIA graphics | 30 to 40 ms | 0.7 to 0.8 ms | 2.5 to 3.1 ms | 6.8 ms |
| 0.4.5 | Linux, NVIDIA graphics | 30 to 40 ms | 0.8 ms | 3.0 to 3.3 ms | 6.8 ms |
| 0.4.7 | Linux, NVIDIA graphics | 90 to 100 ms | 0.8 to 1.0 ms | 2.2 to 2.5 ms | 8.4 ms |
| 0.4.8 | Linux, NVIDIA graphics | 90 to 100 ms | 1.0 to 1.1 ms | 2.6 to 2.8 ms | 9.3 ms |
| 0.5.0 | Linux, NVIDIA graphics | about 40 ms | 0.8 to 0.9 ms | 2.4 to 2.6 ms | 9.2 ms |
| 0.6.1 candidate | Linux, NVIDIA graphics | about 400 ms | 0.9 ms | 4.3 to 4.5 ms | 10.7 ms |

Each row has 3 to 14 rounds of one day, so small differences mean little. Compare only rows of the same PC,
and keep in mind that a higher ping causes more and longer rollbacks.

So far:

- The Linux PC is at 2.4 to 2.8 ms instead of 2 ms with a ping up to 100 ms, and its slowest tick took 9.3 ms. By the
  estimate above, a PC at the minimum would drop frames in many rollbacks.
- The PC with Intel graphics is the slowest one we measured. That was before 0.4.7 and 0.4.8 made rollbacks faster on
  Windows, and it hasn't been measured again.
- On the Steam Deck, all ticks stayed far under 16.7 ms. It only had 16 rollbacks in seven rounds though, so it still
  needs a match with a higher ping. It drew about 41 frames per second instead of 60, with a power limit of 8 W and also
  with 15 W. The mod isn't the main cause: training mode runs at about 45 there, both with and without the mod, and
  V-Sync makes no difference. Why the game is that slow there isn't known.
- At 400 ms, rollbacks replayed about 9 ticks on average and 15 at most, and no tick took longer than 10.7 ms. Both
  PCs were fast enough. The match was slow for another reason, see below.

## Very high pings

The game can only run ahead of the other player's inputs by the rollback limit plus the input delay. If the inputs take
longer than that to arrive, it has to wait, and the whole match gets slower. The limit is 7 ticks and the default
delay is 2, which is 9 ticks or 150 ms each way.

In four rounds at a ping of about 400 ms, with a delay of 2 on both sides, the game waited on almost 1 frame out of 4
and ran at about 77% of its speed. The players called it very sluggish.

`tests/online_round_test.cpp` simulates connections. These numbers come from there, with `latency` and `delay` changed
for each row, not from matches. The first row with 410 ms is close to what was measured:

| Ping | Input delay on both sides | Speed of the match |
|---|---|---|
| about 250 ms | 2 | 99% |
| about 315 ms | 2 | 93% |
| about 410 ms | 2 | 73% |
| about 410 ms | 4 | 88% |
| about 410 ms | 5 | 94% |
| about 410 ms | 6 | 98% |

So a higher delay on both sides avoids waiting, and less so if only one player raises it. We don't recommend it: a delay
above 3 feels bad to play, also with rollback, and the rollbacks stay about as long. A match over such a distance can't
feel smooth.

## How to measure

Play an online match with a release build on two PCs, and look for these lines in `bsrollback.log` after each round:

- `time per tick`: average, median, 99% and worst, for all ticks and for ticks with a rollback
- `slow:` the slowest ticks, and what took the time: the game's ticks, loading, saving or GekkoNet
- `frames:` (from 0.6.0) the frame rate and where the time of each frame goes. It is there when the game starts, and
  later whenever frames are slow
- `rollbacks`: how many there were, and how long the longest was

A normal build also has a stress test for a match on one PC: F4 goes back 7 ticks on every tick. Its extra checks make
it slower than a release build, so don't compare the two.

Add a row here when a version was played, also if it got slower. Never fill in a number that nobody measured, and don't
name the exact PC or its owner. The Steam Deck is the exception, because they are all alike.

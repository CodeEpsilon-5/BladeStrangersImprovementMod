# Replays

`bsim_recorder.dll` (`src/extensions/recorder/`) writes every versus match to a file. `bsim_viewer.dll`
(`src/extensions/viewer/`) plays the files, moves through them, and lets a player take over one of the fighters. They
only share the files. The recorder doesn't change a fight (`kUnchanged`), so it can stay on online. The viewer is
offline only (`kOffline`).

| Key | What |
|---|---|
| F2 | Play the newest replay, from the main menu or the character select. During a replay: stop it |
| 1, 2 | Take over the left or the right player's fighter, after 3 seconds |
| 3 | Back to the replay, to where it was taken over |
| 4 | Take over again from the same moment |
| 5, 6 | Slower, faster: 1/4, 1/2, 1, 2 and 4 times |
| 7, 8 | 5 seconds back, 5 seconds on |
| 9, 0 | To the start of the round or the one before it, to the next round |

Any controller or keyboard plays the fighter that was taken over. The other one goes on with its recorded buttons.
When the round is over, the replay goes on from where it was taken over. The tools of the training extension work in
replays too, unless its setting "Also in replays" is off.

Going back and taking over need the rollback extension, because it does the saves.
Every way back also runs one tick, even while the fight stands still. Without it, the hitboxes would stay where they
were, and sounds from later would play on until the fight goes on.

## Files

They are in `bsim\replays`, named after the time, the fighters and the length, and can be renamed, moved and deleted.
A match is written when it is over. If somebody leaves early, the rounds before that are kept.
`src/shared/replay_file.h` reads and writes the format.

A file has, for each round:

- the game's own header (0x58 bytes): characters, colors, stage, round, wins, and the state of the fight's random
  numbers
- the buttons of both players in every tick. Equal ones in a row are kept once, with their number
- the values that the game leaves unset, see below
- a checksum of the fight every 60 inputs. The viewer compares them and says so on the screen if the fight goes
  another way than when it was recorded. Matches from online play have none, because a tick there can still be a guess
  that a rollback corrects later

A change to the game or to the mod that changes how a fight plays out also makes older replays go another way.

A file can come from somebody else, so the viewer refuses it if something can't be right:

- **Size:** at most 9 rounds, and at most an hour of inputs in the whole match. Equal inputs take no room in a file, so
  without a limit a small file could fill the memory of the game. A longer match is still written, but the viewer
  doesn't play it, and the log says so.
- **Round header:** every value that the game uses has to be one that a real match can have:

| Place | What | Allowed |
|---|---|---|
| `+0x00` | Kind of fight | 5 versus, 11 ranked, 12 room, 13 casual |
| `+0x01` | Stage, in the table at `0x5BD060` | 1 to 18. 19 to 21 are leftover test stages |
| `+0x02` | Round, from 0 | up to 8 |
| `+0x03` | Rounds to win | 1 to 5 |
| `+0x04`, `+0x05` | Settings for time and damage | 0 to 3, 0 to 4 |
| `+0x06` | Lower 4 bits: which player came first, 2 for none | 0 to 2 |
| `+0x07` | Whether this is the last round, whoever wins it | 0, 1 |
| `+0x08` | Ticks until the intro was over, or -1 | up to 3600 |
| `+0x10` | State of the fight's random numbers, 16 bytes | not all 0 |
| `+0x20`, `+0x38` | For each fighter: who plays | 0 and 1 a player, 2 the computer |
| ... `+0x01` | Character | 1 to 17 |
| ... `+0x02` | Color | 0 to 7 |
| ... `+0x03` | Rounds won | fewer than needed to win |
| ... `+0x08` | Position, 3 floats | -100 to 100 |
| ... `+0x14` | Two gauges of 16 bits | up to 3000 |

The meaning of `+0x05`, `+0x06` and the second gauge is a guess. The limits are from the game's code, except for the
rounds to win, the intro, the position and the second gauge, which are generous guesses. The values that the game leaves
unset aren't checked, because in a real match they can be anything as well.

## How the game does it

The game has a recorder and a player of its own, for spectators. `src/shared/replay_game.h` uses them.

- The mode is at GameApp `+0xC14` (`kReplayMode`): 0 nothing, 1 records each round, 2 plays them back.
- Recorded rounds are in a list at `+0xC1C`. The game adds one in each round while the mode is 1.
- To play, the viewer fills the list from the file, calls `kReplaySetUp` for the round to begin with, sets the mode to
  2 and goes to the loading screen. A replay begins about 5 seconds later. At the end, the game goes to the screen
  that was given with the mode.
- How far a round is written or read is in memory that the rollback saves. So a rollback, and a load during a replay,
  turn that back too, and nothing else has to be done.
- An online match is played as a versus match, because there is nobody at the other end.

**What the game doesn't record.** It records nothing for the computer, which decides again in a replay. Its first
choice in a round uses the last choice before that, and the game never sets that for a new fighter: `0x1C0660` clears
its memory only up to `+0x2CE4`, and `0x1C1090` reads `+0x2D00`. So the recorder keeps these values just before each
round (state 13), and the viewer puts them back. They are `kUnset` in `src/shared/replay_game.cpp`. Without them, no
replay against the computer went the same way.

**Online**, the game records on only one of the two PCs, the one that spectators are connected to. The recorder can
switch the recording on for the other player too. It then holds back the stream to spectators, which the game would
otherwise start with each round (`kStreamRoundStart`, `kStreamRoundEnd`). Spectators' games are left alone, because
they are playing a recording back already. A finished round is looked at again for two seconds, in case a rollback
still changes its end. A rematch drops the recorded rounds, and begins a new file.

The log has a line for each round with the number of inputs and their hash. Both players' logs should have the same
ones.

## Going back and taking over

- The viewer saves the fight at the start of the round and every 5 seconds, in the slots that extensions have. To go
  back, it loads the last save before the moment, and runs the ticks from there without drawing them. Only a few of
  the saves are kept, so far back in a long round it begins at the start, and the way takes a moment longer.
- An earlier round begins from the main menu, because a save only counts in its own round. The viewer gives the game
  all rounds afresh then. The game resets how far it has read only for the round that it begins with, so a round that
  was left in the middle would go on from there.
- The way to the next round takes a few seconds even at full speed, because the game waits for the winner's voice
  line.
- While a round is taken down and the next one is loaded, the viewer runs only one tick per frame. The game frees the
  old round's textures after a few drawn frames. With many ticks in one frame, both sets of textures have to fit into
  the game's memory for them. With some fighters they don't, and the game then waits forever.
- For the fighter that was taken over, the game's function that reads its buttons is told that nothing is played back
  (`kFighterReadInput`, `kReplayIsReading`). It then asks a controller, like in any other fight.
- While the training tools have paused the fight, going back runs many ticks in one frame. So their pause holds back
  only the first tick of each frame.

## What was tested

By a test extension that plays on its own, with the release build. After every tick it compared the random numbers,
both fighters' positions and their gauges with the recorded match.

- Two-round matches with different fighters and stages, with two players and against the computer, all came out the
  same in every tick. So did they after going back and on, at other speeds, during a pause, after a takeover, in both
  rounds, and after a restart of the game.
- Taking over either fighter, taking over again, and going back after the round was over.
- By hand: taking over with a real controller, and the keys of the viewer.
- Files with mistakes in them, in `tests/replay_file_test.cpp`.
- Recording online between two PCs: two matches, one of them a rematch, at a ping of about 400 ms. The four rounds had
  the same hashes on both sides. One of the recordings was played back afterwards, with a takeover. The viewer didn't
  report a difference.

Not tested: spectators in a recorded online match. For that, switch "Record online matches" on for all players, and
compare the lines `recorder: round` in the logs. They should have the same hashes.

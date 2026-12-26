# Rematch after an online match

From reading game.exe and the match logs.

## How the game ends a match

LGameMode_battle ([0x9F08EC], tick 0x4DBC50) is a state machine: current state +0x20, next +0x24, ticks to wait before
the next state +0x2C. Between two rounds the online session stays open and nothing is synchronized (N+0x1A = 0).

- 0x14 counts the win (a byte per player, match+0x997A and +0xE822; match = [[0x9F0860]+0x9E4]).
- 0x15 waits for the end of the synchronized section. 0x17 is the win pose.
- **0x1B decides:** if a player has battle+0x64 wins, 0x20 (match over, result screen). Otherwise 0x1C (another round).
- 0x1C to 0x1E fade out and tell the other side "ready for the next round"; 0x23 waits for them.
- 0x1F counts the round up (+0x50), removes the fighters, and goes to 0x02, which sets up the round.
- Round 0 with +0x6C = 0 is what makes a round the first: full intro, no gauge carried over (0x4E3600).
- Game type at +0x3C: 0x0B ranked, 0x0C room, 0x0D casual. The names are inferred from the rating code and the menu.

## What the mod does

1. Before 0x1B, when the match is over, it asks. While it waits it keeps +0x2C at 1, the game's own way to wait, so
   the rest of the tick, including the check for a lost connection, still runs.
2. Both want a rematch: wins back to 0-0, so 0x1B picks "another round" itself.
3. After 0x1F has counted up: round 0, +0x68, +0x6C and +0x74 cleared.
4. The recorded rounds are dropped. The game numbers them through the whole session and indexes a 9-entry array in
   [0x9F0924] with that number (0x5A84C0, not checked), so a tenth round would write past its end.
5. The round banner is reset. Otherwise the first round after a rematch still says "Round 2": the banner's sprite
   (battle+0x120, started by 0x4E5F50) has "Round 1" as its own picture. For later rounds the game puts other textures
   over it (0x4CEF50, a list at sprite+0xB4) and never takes them off. 0x4CF290, the game's own reset, empties that list.

No question while someone watches the match: their game would go on to the results. Others in the room don't matter.

The vote is in src/loader/rematch_vote.h: the copy with the lower Steam id decides, so the two can't disagree while the
connection works. Messages are reliable, on P2P channel 72. No answer within 15 s means no.
Confirm and cancel do nothing for the first 0.75 seconds, because the players may still be pressing buttons for the fight.
The two buttons are dark during that time.
The bar shows the time left to answer. After answering, it shows the time that the other player has left.

## Match wins (src/loader/match_wins.cpp)

"wins (matches)" below the health bars, next to each player's round-win circles, for example "2 (3)" and "1 (3)", P1 on
the left. Room and casual matches, for the fighters only; the other player needn't have the mod.

- Each copy counts for itself, when a match is over (before 0x1B, with or without a rematch). A draw is a
  match without a win. A match that ends by a lost connection doesn't count at all.
- It counts per person, not per side: one score for everyone in the room we have played. It starts over when either player
  leaves the lobby, so both screens agree.
- It only shows from state 9 on, the first with a picture. tests/hud_preview.cpp draws it without the game.
- Below it, above the connection icon: the ping and the longest rollback of the last second, small. It shows whenever a
  round is played with rollback, ranked included, and not between rounds. Both are drawn by src/loader/hud_view.h.

## What was tested

Our logs of online matches have rematches in most versions since 0.4.2, always in rooms: up to two in a row, and also
matches after which a player didn't want one.

The logs don't show these, so check them in the game:

- The first round after a rematch: the banner says "Round 1", no lamps are lit, and the intro, gauges and music are right.
- No answer until the time is up. The log has the same line for that as for "no".
- Casual matches: the line "rematch: match 1 is over" should have game type 0xd and "asking".
- More than 9 rounds in one session.
- Closing the game while the question is up.

## Known effects

- A match followed by a rematch skips the result screen, so the game's own win/loss records probably miss it.
- A saved replay holds only the last match.

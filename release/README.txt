Blade Strangers Improvement Mod (BSIM) @VERSION@, rollback @ROLLBACK@
Rollback netcode, rematches and more for the Steam version of Blade Strangers
By CodeEpsilon-5

An unofficial, free mod. It is not made or endorsed by the developers or the publisher of the game.
This is an early version. Matches can still desync or crash. Please read "What has been tested" below.

Most of this project was made by AI. For safety and stability, you are encouraged to review the source code
and build the mod yourself. README.md in the source package explains how.


WHAT IT DOES

- Plays online matches with rollback instead of the game's own netcode, if both fighters have the mod.
  Against someone without the mod, the game's own netcode is used.
- Lets both players choose a rematch after a room or casual match. No rematch is offered while someone watches.
- Shows your score against the other player above the health bars, as "wins (matches)", and the ping and
  rollback at the bottom of the screen.
- Adds a menu (F1) with the netplay settings, and shows who in your lobby has the mod.
- Brings a controller back when you unplug it and plug it in again.
- Shows hitboxes and a frame meter in training mode, and can pause, save and load there.
- Records versus matches, and plays them back. You can take over a fighter in a replay.
- Has more sizes for the window, a borderless window, and a choice of monitor.

The mod used to be called BSRollback. Its settings and log files still have that name. Rollback and
rematches need this version on both sides: they don't work together with versions before 0.4.3.


INSTALL

1. Close the game.
2. In Steam, right-click Blade Strangers > Manage > Browse local files.
3. Copy winmm.dll, bsrollback.ini and the bsim folder into that folder, next to game.exe.
4. Linux and Steam Deck only: right-click the game > Properties > General > Launch Options, and enter
   WINEDLLOVERRIDES="winmm=n,b" %command%
5. Start the game and press F1. The mod's menu should open.

To update, copy the new files over the old ones. If you had version 0.5.0, you can also delete
bsim\bsim_rollback.dll: the rollback is now in bsim\extensions. To uninstall, delete winmm.dll, bsrollback.ini and the
bsim folder, and clear the launch option.

Without bsim\extensions\bsim_rollback.dll, the rest of the mod still works, but online matches use the game's
own netcode. The mod tells you so when the game starts.


IF AN ANTIVIRUS PROGRAM REMOVES OR BLOCKS THE MOD

Antivirus programs, such as Windows Defender, sometimes take a mod like this for a virus, because it changes how
the game works while it runs. What happens depends on the file:

- bsim_rollback.dll: the game starts, and a message says that the rollback is missing or can't be loaded.
- winmm.dll removed: the game starts without the mod. F1 does nothing, and there is no new bsrollback.log.
- winmm.dll blocked or damaged: the game may close right away or show a Windows error, also without a new
  bsrollback.log. The mod can't show a message then, because none of it runs.

What to do:

1. Open Windows Security > Virus & threat protection > Protection history. It lists what Defender did, with the file
   and the name of the threat.
2. Check that your download is from the mod's release page, for example as in "Check your download" below.
3. If it is, and you trust it, restore and allow the file in the protection history, or allow it and install the mod
   again. You don't need to turn the antivirus program off. If you aren't sure, uninstall the mod: delete winmm.dll,
   and the game starts without it.
4. Please report the name of the threat and the file, so that it can be sent to Microsoft as a false alarm.


EXTENSIONS

Extensions are DLLs that add something to the mod. These are part of it:

- bsim_rollback.dll: the rollback.
- bsim_training.dll: tools for training mode, offline only. Insert saves the moment and Delete goes back to it. Home
  pauses, and End goes one frame ahead. Page Up shows the hitboxes, and Page Down the frame meter.
- bsim_recorder.dll: writes local versus matches to bsim\replays. It does so unless you switch it off. Recording
  online matches is experimental and has to be switched on.
- bsim_viewer.dll: plays those replays. F2 plays the newest one, from the main menu or the character select, and the
  menu has a list. 1 and 2 take over a fighter, 3 goes back to the replay, and 4 tries again. 5 and 6 change the
  speed, 7 and 8 go 5 seconds back or on, and 9 and 0 go to another round.
- bsim_display.dll: the size, frame and monitor of the window. It changes nothing until you choose something.
- bsim_drawing.dll: makes the game wait less for the graphics driver, which can make it faster. If something on the
  screen looks wrong, switch this one off first.

If you don't want one, switch it off or delete its DLL. To add another one, put it into
bsim\extensions and start the game. The Extensions tab of the menu (F1) lists them, says why one wasn't loaded, and
switches them on and off. Some need a restart of the game for that. During an online match, a switch waits until the
match is over.

Some extensions only run offline, like training tools. The mod switches them off when you enter a lobby, and on again
after you leave it. Ones that change how online fights play out aren't possible yet, so the mod doesn't load them.

Only use extensions from people you trust: they can do anything on your PC. If one crashes the game while it starts,
the mod leaves it out the next time. If it crashes the game later, delete its DLL.


PLAY ONLINE

- Both fighters need the mod, with rollback versions that work together. The Lobby tab of the menu (F1) shows
  who has it and whose rollback works with yours.
- Play in a room or a lobby as usual. Rollback starts by itself.
- Input delay (Netplay tab): higher means fewer and shorter rollbacks, lower means a faster response.
  You only set it for your side, and can change it during a match. The default is 2 frames.
- With a ping above about 250 ms, the match gets slower with the default delay, because the game has to wait for
  the other player's inputs. No setting makes a match over such a distance feel smooth. A higher delay means
  less waiting, but anything above 3 frames feels bad to play.
- Rollback limit: how many frames the game may go back, 7 at most. It applies from the next round.
- "Use rollback online" turns the rollback off and on again from the next round.
- Others in a room can watch.


WHAT HAS BEEN TESTED

The page of each release says how it was tested:
https://github.com/CodeEpsilon-5/BladeStrangersImprovementMod/releases

A candidate of version 0.6.1 was played online between a Windows PC and a Linux PC, both with NVIDIA graphics: two
matches (four rounds) with rollback, one of them a rematch, at a ping of about 400 ms, without a desync or a
crash. The match was sluggish: the game waited on almost 1 frame out of 4. Both PCs recorded both matches, and the
recordings had the same inputs.

Replays and takeover were tried offline on one PC, and compared with the recorded matches. A recording of the
online match at 400 ms was also played back, with a takeover, and it worked well. The menu was tried in the
game, with its new tabs and sizes. Hitboxes still showed correctly after resizing the window; at uneven sizes,
the game adds black bars. A bigger window and the borderless one were used on Linux. The other display
settings and the save slots for extensions haven't been confirmed in the game.

Version 0.5.0 was played online between a Steam Deck and a Linux PC with NVIDIA graphics: three matches
(seven rounds) with rollback, one of them a rematch, at a ping of about 40 ms, without a desync or a crash. The
Steam Deck drew about 41 frames per second instead of 60. The game is slow there without the mod too, with about
45 in training mode. A candidate of 0.5.0 was also played on a Windows PC with NVIDIA graphics: 14 rounds at a ping
of about 45 ms. In one of them, the two games differed during the intro. The other rounds had no desync. On the way
back to the room after the last one, the game crashed, see below.

Version 0.4.8 was played online between a Windows PC and a Linux PC, both with NVIDIA graphics: three matches
(six rounds) with rollback and two rematches, at a ping of about 95 ms, without a desync. After the last match, the
game crashed on the Windows PC. Versions 0.4.7, 0.4.5 and 0.4.3 were played without a desync or a crash, the last
two with a Windows PC with Intel graphics at 30 to 40 ms. Before that, a test build was played by three people on
Linux, with one of them watching each round.

Version 0.5.0 has a fix for that crash. It is a bug of the game itself: it could happen when both players left a
match at almost the same time.

New since 0.5.0:
- Extensions besides the rollback, and switching them on and off.
- The training tools, replays, display settings and faster drawing. See "Extensions" above.
- The window of the menu can be resized: drag an edge or a corner. If its tabs don't fit, they scroll with the
  arrows or the mouse wheel.
- A message when the game starts if the rollback is missing or can't be loaded.
- The log names files that the game couldn't read, and fighters whose hitbox data is damaged.
- If the game runs slowly, the log says where the time of the frames goes.
- A fix for a crash after an online match, on the way back to the room. See "Known problems" below.

Nobody has tested these with any version, as far as we know:
- Rollback with AMD graphics on Windows.
- Slower PCs. They may stutter during rollbacks. The game has 16.7 ms for each frame. The slowest one on
  Windows took 8.3 ms with version 0.4.8, but 16.9 ms with earlier ones.
- Ranked matches.
- Playing against, or being watched by, someone without the mod.
- Two spectators at the same time.
- Recording online matches with spectators.

Known problems:
- The game can crash after an online match, on the way back to the room. It doesn't happen every time: we saw
  it once, with a 0.5.0 candidate on Windows, and all earlier versions with rollback can have it. Rollback
  could make the game delete the match's data too early. This version has a fix. The crash hasn't come back
  since, but the fix has had little testing. If it still happens to you, please send the logs of both players.
- A replay once didn't start while the game showed "Unlocked New Plate". Close that box first.
- With 0.5.0, the two games once differed during the intro of a round. The cause isn't known.
- With 0.5.0 on another Linux PC, the game crashed once at the start of a round, before rollback began. The
  likely cause is a damaged game file, because Steam then replaced files there. If this happens to you,
  right-click the game in Steam > Properties > Installed Files, and verify the files.
- With 0.5.0 on a Windows PC, the game crashed once as it started. An antivirus program may have blocked a part
  of the mod, but that isn't certain yet. See "If an antivirus program removes or blocks the mod" above.
- With an early test build, the game once froze on the room screen after opening Room Info. The cause isn't
  known.
- A match followed by a rematch skips the result screen, so the game's own win and loss records
  probably don't count it.
- A replay saved by the game itself only holds the last match of a series of rematches.


REPORT A PROBLEM

Close the game and copy bsrollback.log from the game's folder before you start the game again, because
the next start overwrites it. If the game is stuck, wait 15 seconds before you close it, so the mod can
write down where it is stuck. Send the logs of both players, if you can, and say what happened and when.
The log has no player names or Steam IDs. It does have times, details about your system, and pings.


CHECK YOUR DOWNLOAD (OPTIONAL)

The release files are built on GitHub from the public source, at
https://github.com/CodeEpsilon-5/BladeStrangersImprovementMod. To check that yours is one of them, install the
GitHub CLI (cli.github.com), sign in with "gh auth login", and run this in the folder with the zip:
gh attestation verify @NAME@.zip -R CodeEpsilon-5/BladeStrangersImprovementMod


CONTRIBUTE

Send patch files to bsim@codeepsilon5.moe by e-mail, or to @codeepsilon5 on Discord. By sending a
patch, you agree that it comes under the same license as the mod, including the additional permission in
LICENSE-EXCEPTION.txt.


LICENSE

Copyright (C) 2026 CodeEpsilon-5

BSIM is free software: you can redistribute it and modify it under the terms of the GNU General
Public License, version 3, as published by the Free Software Foundation. It comes with ABSOLUTELY NO
WARRANTY. The license is in LICENSE.txt. LICENSE-EXCEPTION.txt adds a permission to combine the mod with
Blade Strangers and share the result.

The source code of this version is in @NAME@-source.zip, which is offered in the same place
as this download. If you pass the mod on, pass on the source as well, and keep the three
license files.

The DLLs contain GekkoNet, zpp::bits, MinHook, Dear ImGui and other libraries. Their notices and
licenses are in LICENSES.txt.

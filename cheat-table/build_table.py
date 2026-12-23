#!/usr/bin/env python3
"""Builds BladeStrangers.CT, the Cheat Engine table for Blade Strangers (Steam).

    python3 build_table.py                        write BladeStrangers.CT next to this script
    python3 build_table.py --check game_dec.exe   first check the addresses against a decrypted game.exe
                                                  (which isn't included)

This file is the source. Edit the lists below and run it; never edit the .CT by hand,
because the next run overwrites it.

Addresses here are Ghidra addresses (image base 0x400000). The script turns them into
game.exe+offset, because the game uses ASLR.

How sure we are of each entry:
    OK     confirmed in the running game
    CODE   read from the game's code, not tested in game yet
    GUESS  the address is right, but the meaning is a guess
When you test something in game, change its level here.
"""
import argparse
import struct
import sys
import xml.etree.ElementTree as ET
from pathlib import Path

BASE = 0x400000
OK, CODE, GUESS = "confirmed", "untested", "guess"
COLORS = {OK: "008000", CODE: "000000", GUESS: "808080"}  # BGR

# ---------------------------------------------------------------- value names

CHARACTERS = {
    1: "cop_sol", 2: "cop_ali", 3: "cop_lio", 4: "uhr_kws", 5: "uhr_nok", 6: "cop_mas",
    7: "nic_hel", 8: "uhr_emi", 9: "nic_cul (Curly Brace)", 10: "ori_lin (Lina)",
    11: "ycg_sho (Shovel Knight)", 12: "nic_quo (Quote)", 13: "nic_isa (Isaac)",
    14: "int_gun (Gunvolt)", 15: "uhr_bkw", 16: "poy_pia", 17: "nic_aba",
}

# The game's own names, from the table at 0x88F750.
GAME_MODES = dict(enumerate("""INIT TITLE_DEBUG DEBUG_LANGUAGE_SELECT APM_TESTMENU AIME_ACCESSCODE AIME_CARDREAD
APM3_MAINMENU APM3_VSONLY_TOP BOOT_LOGO OP_MOVIE TITLE MAINMENU OPTION MANUAL PROFILE RECODE TUTORIAL_SELECT
MISSION_SELECT START_TRAINING START_VERSUS START_STORY START_ARCADE TAT_EVENT STORY_MODE_CTRL SURVIVAL
SELECT_CHARA HARIAI BATTLE RESULT SURVIVAL_RESULT GAMEOVER ONLINE_TOP ONLINE_ROOM ONLINE_RANKING TEST_SCENARIO
TESTVIEW_PARTICLE_WORLD0_FG TEST_PREVIEW_EFFECT TEST_PREVIEW_STGBG TEST_PREVIEW_CHARACTER TEST_PREVIEW_SSDATA
TEST_PREVIEW_EMOTIONAL_CUTIN""".split()))

BATTLE_TYPES = {7: "Training", 8: "Tutorial", 9: "Challenge", 11: "Ranked", 12: "Room", 13: "Casual"}
MATCH_STATES = {
    0x00: "Load", 0x02: "Set up the round", 0x14: "Count the win", 0x15: "Wait for the end of the online section",
    0x17: "Win pose", 0x1B: "Decide: next round or match over", 0x1C: "Next round: fade out",
    0x1F: "Next round: count up", 0x20: "Match over", 0x23: "Next round: wait for the other player",
}
ROOM_STATES = {
    0xC8: "Create or search form", 0x12C: "Creating", 0x1F4: "Joining", 0x258: "Room menu", 0x259: "Leave the room?",
    0x280: "Ready",
}
STREAM_STATES = {1: "Start", 2: "Open", 3: "Fewer than 180 inputs", 4: "The rest", 5: "Last inputs"}
REPLAY_MODES = {0: "None", 1: "Recording", 2: "Playing back"}
INPUT_SOURCES = {0: "Player", 1: "Other device", 2: "CPU"}
ROUND_RESULTS = {0: "P1 wins", 1: "P2 wins", 2: "Draw"}

# ---------------------------------------------------------------- structures
# name -> list of (offset, type, description, level[, option])
# Types: byte word dword qword float ptr hex8 hex16 hex32. Signed values: sword, sdword.
# Option: a dict of value names, or for ptr the name of the structure it points to.

FIGHTER = [
    (0x0000, "ptr", "Vtable (LCharacter_* class)", OK),
    (0x0004, "dword", "Reference count", OK),
    (0x002C, "hex16", "Status bits 1", GUESS),
    (0x002E, "hex16", "Status bits 2", GUESS),
    (0x0032, "word", "Freeze timer 1 (hit stop?)", GUESS),
    (0x0036, "word", "Freeze timer 2 (hit stop?)", GUESS),
    (0x003A, "word", "Freeze timer 3 (hit stop?)", GUESS),
    (0x005C, "float", "Position X", CODE),
    (0x0060, "float", "Position Y", CODE),
    (0x0064, "float", "Position Z", CODE),
    (0x0080, "float", "Push speed X (dies out)", CODE),
    (0x00B8, "ptr", "Animation object 1", CODE),
    (0x00C0, "ptr", "Animation object 2", CODE),
    (0x00C8, "hex32", "Sprite (start, see BS_Sprite)", OK),
    (0x0F78, "hex32", "Flash color (RGBA)", CODE),
    (0x0F88, "dword", "Flash blend mode", CODE),
    (0x1BDA, "sword", "Health", CODE),
    (0x1BDC, "sword", "Recoverable health (limit for healing)", CODE),
    (0x1BDE, "sword", "Max health", CODE),
    (0x1BE0, "sword", "Skill gauge (1000 per bar)", CODE),
    (0x1BE2, "sword", "Skill gauge max", CODE),
    (0x1BE4, "sword", "Special mode gauge (Heat Up?)", GUESS),
    (0x1BE6, "sword", "Special mode gauge max", GUESS),
    (0x1BF3, "hex8", "Flags (bit 1: health stops at 1)", CODE),
    (0x1C1C, "sword", "Combo: hits taken", CODE),
    (0x1C22, "hex16", "Action id (being hit: about 166 to 189 hex)", CODE),
    (0x1C47, "hex8", "Facing (bit 0)", CODE),
    (0x1C48, "dword", "Input source", CODE, INPUT_SOURCES),
    (0x1C4C, "ptr", "Character data", CODE),
    (0x1C58, "dword", "Player index (0 = P1)", CODE),
    (0x1C60, "hex32", "Input buffer (start)", CODE),
    (0x24B4, "hex32", "Input buffer: buttons 1", CODE),
    (0x24B8, "hex32", "Input buffer: buttons 2", CODE),
    (0x263A, "hex8", "Flags", GUESS),
    (0x26C8, "sword", "Combo limit value (changes by 10 per hit)", GUESS),
    (0x2A16, "byte", "Special mode (1 = special gauge in use)", GUESS),
    (0x2BBA, "sword", "Damage of the last hit", CODE),
    (0x2BBE, "sword", "Combo damage", CODE),
]
FIGHTER_SIZE = 0x2D40

HUD = [
    (0x00, "dword", "Character", CODE, CHARACTERS),
    (0x04, "dword", "Color?", GUESS),
    (0x08, "sword", "Health", CODE),
    (0x0A, "sword", "Recoverable health", CODE),
    (0x0C, "sword", "Max health", CODE),
    (0x10, "float", "Health ratio", CODE),
    (0x14, "sword", "Skill gauge", CODE),
    (0x16, "sword", "Skill gauge max", CODE),
    (0x1C, "dword", "Gauge state (1 = low health, 2 and 3 = special)", GUESS),
    (0x20, "byte", "Facing", CODE),
    (0x22, "sword", "Combo count", CODE),
    (0x24, "sword", "Combo limit value (copy of fighter+26C8)", GUESS),
    (0x26, "byte", "Rounds won", CODE),
    (0x28, "sword", "Damage", CODE),
    (0x2A, "sword", "Combo damage", CODE),
    (0x2C, "sword", "Max combo damage", CODE),
]
HUD_START, HUD_STRIDE = 0x18788, 0x74

PLAYER_SETUP = [
    (0x9948, "byte", "Player active", CODE),
    (0x994C, "dword", "Input device number", OK),
    (0x9960, "dword", "Character", CODE, CHARACTERS),
    (0x9964, "dword", "Color?", GUESS),
    (0x9968, "hex32", "Fighter handle", CODE),
    (0x997A, "byte", "Rounds won", CODE),
    (0x9988, "hex32", "Key table for bs_ReadButtons (start)", CODE),
]
PLAYER_STRIDE = 0x4EA8

BATTLE = [
    (0x00000, "ptr", "Vtable (GameStatManager)", CODE),
    (0x00004, "dword", "Reference count", CODE),
    (0x18768, "dword", "Battle type", CODE, BATTLE_TYPES),
    (0x18874, "dword", "Fight phase (1 = fight, 2 or 3 = inputs blocked)", CODE),
    (0x188EC, "hex32", "Training settings (start)", CODE),
    (0x18920, "dword", "Training dummy control (0 to 2)", GUESS),
]

ROUND = [
    (0x00, "ptr", "Vtable (LGameMode_battle)", CODE),
    (0x20, "dword", "State", CODE, MATCH_STATES),
    (0x24, "dword", "Next state", CODE, MATCH_STATES),
    (0x28, "dword", "State 3", GUESS),
    (0x2C, "dword", "Ticks to wait before the next state", CODE),
    (0x3C, "dword", "Battle type", CODE, BATTLE_TYPES),
    (0x50, "dword", "Round index (0 = first round)", OK),
    (0x54, "dword", "Last possible round index", CODE),
    (0x58, "sdword", "Round timer (72 per displayed second)", CODE),
    (0x5C, "sdword", "Round timer start (7128 = 99 s)", CODE),
    (0x60, "byte", "Infinite timer (1 = on)", CODE),
    (0x64, "dword", "Rounds needed to win", CODE),
    (0x68, "byte", "Deciding round?", GUESS),
    (0x6C, "dword", "Extra round? (0 in round 0 = first round of a match)", GUESS),
    (0x70, "dword", "Why the round ended (1 = time up?)", GUESS),
    (0x74, "dword", "Round result", CODE, ROUND_RESULTS),
]

CONTEXT = [
    (0x794, "dword", "Game mode", CODE, GAME_MODES),
    (0x9E0, "ptr", "Menus open over the fight (0 = none)", CODE),
    (0x9E4, "ptr", "Battle object", OK, "BS_Battle"),
    (0x9E8, "ptr", "Manager 1", GUESS),
    (0x9F4, "ptr", "Manager 2 (keeps object handles)", GUESS),
    (0xC14, "dword", "Replay mode", CODE, REPLAY_MODES),
    (0xC1C, "ptr", "Recorded rounds: begin", CODE),
    (0xC20, "ptr", "Recorded rounds: end", CODE),
    (0xC28, "ptr", "Round being recorded", CODE, "BS_ReplayRound"),
    (0xC2C, "ptr", "Round being played back", CODE, "BS_ReplayRound"),
]

RNG = [
    (0x00, "ptr", "Vtable (RRandomXor32)", OK),
    (0x04, "hex32", "State x", OK),
    (0x08, "hex32", "State y", OK),
    (0x0C, "hex32", "State z", OK),
    (0x10, "hex32", "State w", OK),
]

DEVICE = [
    (0x20, "dword", "Queue: write position", OK),
    (0x24, "dword", "Queue: count", OK),
] + [(0x28 + i * 0x34, "hex32", f"Queue entry {i}: button mask", OK) for i in range(5)]

# RDeviceImpl on winmm: feeds the rebindable buttons.
JOYSTICK = [
    (0x34, "dword", "Joystick number", CODE),
    (0x38, "byte", "Connected", CODE),
    (0x39, "byte", "Can be read (0 = the game gave up on it)", CODE),
]

# The online session object. It always exists.
NET = [
    (0x0000, "ptr", "NetComData2", OK, "BS_NetComData2"),
    (0x0004, "ptr", "Session (players)", OK, "BS_NetPlayers"),
    (0x0008, "dword", "Reason of the error", CODE),
    (0x000C, "dword", "Time of its last tick (timeGetTime)", CODE),
    (0x0018, "byte", "Session exists", OK),
    (0x0019, "byte", "This tick had to wait", CODE),
    (0x001A, "byte", "Inputs are exchanged", OK),
    (0x001B, "byte", "Flag 1B (briefly 1 around a start)", GUESS),
    (0x001C, "byte", "Synchronized start done", OK),
    (0x001D, "byte", "Spectator: waiting for more inputs", CODE),
    (0x001E, "byte", "Input delay is changing", OK),
    (0x001F, "byte", "Error", CODE),
    (0x0023, "byte", "Flag 23 (1 during a round)", GUESS),
    (0x0029, "byte", "Flag 29", GUESS),
    (0x002A, "byte", "End requested (2, then 3)", OK),
    (0x002C, "byte", "End requested, second flag", CODE),
    (0x130A, "word", "Ticks waited for an input (error above 1800)", CODE),
    (0x1310, "dword", "Next frame to send an input for", OK),
    (0x5BEE, "word", "Input delay in ticks", OK),
    (0x5CA4, "hex32", "Lock 1", CODE),
    (0x5CBC, "hex32", "Lock 2", CODE),
] + [(0x1774 + 0x378 * p + o, t, f"P{p+1} device: {d}", CODE) for p in (0, 1) for o, t, d in (
    (0x318, "hex32", "button mask"), (0x374, "dword", "queued inputs (0 = one per tick)"))]
NET_SIZE = 0x5D04

NET_MANAGER = [
    (0x000, "ptr", "Vtable (NetPlayManager)", CODE),
    (0x01C, "hex32", "Lock of the stream to spectators", CODE),
    (0x170, "ptr", "Stream: pointer to the session pointer", CODE),
    (0x344, "ptr", "Connection to the other player (SteamP2PSession)", CODE),
    (0x40C, "sdword", "Stream: index of the recorded round (-1 = none)", CODE),
    (0x414, "dword", "Stream: state", CODE, STREAM_STATES),
    (0x420, "ptr", "Stream: address of the number of inputs sent or received", CODE),
    (0x8E8, "ptr", "Stream: newest buffer", CODE, "BS_StreamBuffer"),
]
NET_MANAGER_SIZE = 0x910

# Inputs on their way to or from the spectators, 40 bytes per tick.
STREAM_BUFFER = [
    (0x08, "ptr", "RMemBlock that owns the memory", CODE),
    (0x0C, "ptr", "Inputs", CODE),
    (0x10, "dword", "Count", CODE),
]
REPLAY_ROUND = [
    (0x38, "dword", "P1 inputs read", CODE),
    (0x3C, "dword", "P2 inputs read", CODE),
    (0x40, "dword", "P1 inputs recorded", CODE),
    (0x44, "dword", "P2 inputs recorded", CODE),
    (0x50, "hex32", "Flags (1 recording, 2 being read, 4 has a header)", CODE),
]

NET_COM_DATA = [
    (0x24, "dword", "Session state", CODE),
    (0x28, "hex32", "Request (11 = round over, 13 = leave)", CODE),
]
NET_PLAYERS = [
    (0x014, "dword", "Own role (2 = spectator)", CODE),
    (0x428, "qword", "Own Steam id", CODE),
    (0x438, "qword", "Host's Steam id", CODE),
    (0x578, "hex32", "Lock", CODE),
] + [(0x118 + 0xB0 * i + o, t, f"Member {i+1}: {d}", CODE) for i in range(4) for o, t, d in (
    (0x00, "qword", "Steam id"), (0x08, "byte", "player (0 or 1, 255 = none)"),
    (0x10, "hex8", "role (lowest 2 bits: 1 = fighter, 2 = spectator)"), (0x14, "hex32", "flags (4000000 = gone)"))]

# LGameMode_onlineMode_room and the room it shows. No fixed address known: find the screen by its vtable.
ROOM_SCREEN = [
    (0x000, "ptr", "Vtable (LGameMode_onlineMode_room)", CODE),
    (0x014, "dword", "State", CODE, ROOM_STATES),
    (0x020, "dword", "State to go back to after a panel", CODE, ROOM_STATES),
    (0x024, "dword", "Which panel", CODE),
    (0x390, "ptr", "Room", CODE, "BS_Room"),
    (0x394, "ptr", "Session (+24 = state)", CODE),
    (0x484, "byte", "Ready wanted", CODE),
    (0x4B8, "byte", "Ready confirmed", CODE),
    (0x4BC, "byte", "Input locked", CODE),
]
ROOM = [
    (0x10, "dword", "Role (1 = host)", CODE),
    (0x14, "dword", "Type", CODE),
    (0x18, "dword", "Status", CODE),
    (0x20, "byte", "Players", CODE),
    (0x35, "byte", "Locked", CODE),
]

VOICE = [
    (0x04, "ptr", "RSoundData", OK, "BS_SoundData"),
    (0x28, "ptr", "Voice state", OK, "BS_VoiceState"),
]
VOICE_STATE = [
    (0x04, "ptr", "RSoundData", OK, "BS_SoundData"),
    (0x0C, "dword", "Loop", CODE),
    (0x10, "ptr", "IXAudio2SourceVoice", CODE),
    (0x30, "dword", "Finished", CODE),
]
SOUND_DATA = [
    (0x04, "dword", "Reference count", OK),
    (0x0C, "ptr", "Samples object (+0C samples, +10 size)", CODE),
    (0x3C, "dword", "Times held", OK),
    (0x40, "dword", "Times playing", OK),
]

VERTEX_BUFFER = [
    (0x0C, "hex32", "Next buffer (1 = end)", OK),
    (0x14, "ptr", "Data", OK),
    (0x58, "dword", "Size in bytes", OK),
    (0x90, "hex32", "Flags (bit 0 changed, bit 1 locked)", OK),
    (0x94, "dword", "OpenGL buffer id", OK),
]
INDEX_BUFFER = [
    (0x0C, "hex32", "Next buffer (1 = end)", OK),
    (0x14, "ptr", "Data", OK),
    (0x18, "dword", "Index count (16-bit indices)", OK),
    (0x24, "hex32", "Flags (bit 0 changed)", OK),
    (0x28, "dword", "OpenGL buffer id", OK),
]

TEXTURE = [
    (0x14, "ptr", "Pixels", OK),
    (0x1C, "word", "Width", CODE),
    (0x1E, "word", "Height", CODE),
    (0x24, "dword", "Size in bytes", OK),
    (0x28, "dword", "Bytes per row", CODE),
    (0x37, "byte", "Has to be sent to the GPU", OK),
    (0x5C, "dword", "OpenGL texture id", OK),
]
# A fighter's sprite, at fighter+C8. Two layers, each with a few textures.
SPRITE = [
    (0x838, "ptr", "Palette", CODE),
    (0x83C, "ptr", "Palette effect", CODE),
    (0x840, "ptr", "Sprite file", OK),
] + [e for n, (current, textures, frames) in enumerate(((0x846, 0x858, 0x898), (0x8A8, 0x8B8, 0x8F8)))
     for e in [(current, "word", f"Layer {n}: texture in use", CODE)]
     + [(textures + 4 * i, "ptr", f"Layer {n}: texture {i}", CODE, "BS_Texture") for i in range(8)]
     + [(frames + 2 * i, "word", f"Layer {n}: frame in texture {i}", CODE) for i in range(8)]]

STRUCTURES = {
    "BS_Fighter": FIGHTER,
    "BS_Battle": BATTLE
    + [(o + p * PLAYER_STRIDE, t, f"P{p+1} {d}", *r) for p in (0, 1) for o, t, d, *r in PLAYER_SETUP]
    + [(HUD_START + p * HUD_STRIDE + o, t, f"P{p+1} HUD {d}", *r) for p in (0, 1) for o, t, d, *r in HUD],
    "BS_GameMode_battle": ROUND,
    "BS_GameContext": CONTEXT,
    "BS_Random": RNG,
    "BS_InputDevice": DEVICE,
    "BS_Joystick": JOYSTICK,
    "BS_NetSession": NET,
    "BS_NetPlayManager": NET_MANAGER,
    "BS_StreamBuffer": STREAM_BUFFER,
    "BS_ReplayRound": REPLAY_ROUND,
    "BS_NetComData2": NET_COM_DATA,
    "BS_NetPlayers": NET_PLAYERS,
    "BS_RoomScreen": ROOM_SCREEN,
    "BS_Room": ROOM,
    "BS_Texture": TEXTURE,
    "BS_Sprite": SPRITE,
    "BS_Voice": VOICE,
    "BS_VoiceState": VOICE_STATE,
    "BS_SoundData": SOUND_DATA,
    "BS_VertexBuffer": VERTEX_BUFFER,
    "BS_IndexBuffer": INDEX_BUFFER,
}

# ---------------------------------------------------------------- globals
# (symbol, address, type, description, level)

GLOBALS = [
    ("bs_pContext", 0x9F0860, "ptr", "Pointer to the game context (mode, battle)", OK),
    ("bs_pGameApp", 0x9F36AC, "ptr", "Pointer to GameApp", OK),
    ("bs_pRound", 0x9F08EC, "ptr", "Pointer to LGameMode_battle (0 outside a match)", OK),
    ("bs_ObjectTable", 0x9F1538, "ptr", "Object table: 1024 object pointers", CODE),
    ("bs_ObjectGenerations", 0x9F2538, "hex32", "Object table: 1024 generation numbers", CODE),
    ("bs_RngA", 0x9E2428, "ptr", "Random generator A (effects, menus)", OK),
    ("bs_RngB", 0x9E243C, "ptr", "Random generator B (the fight)", OK),
    ("bs_pRngA", 0x9F36F0, "ptr", "Pointer to random generator A", OK),
    ("bs_pRngB", 0x9F36EC, "ptr", "Pointer to random generator B", OK),
    ("bs_pInputManager", 0x9F36D8, "ptr", "Pointer to the input manager", OK),
    ("bs_pNetSession", 0x9F091C, "ptr", "Pointer to the online session object", OK),
    ("bs_NoSteamId", 0x9D4820, "hex32", "The Steam id that an empty member record holds", CODE),
    ("bs_MemBlocksInUse", 0xA1DF9C, "dword", "Number of RMemBlocks in use", CODE),
    ("bs_NetButtonTable", 0x89108C, "hex32", "Online: 15 masks, the buttons sent over the network", CODE),
    ("bs_pNetPlayManager", 0x9F0924, "ptr", "Pointer to NetPlayManager (connections; streams rounds to spectators)", CODE),
    ("bs_pSharedNetData", 0xA1F7C0, "ptr", "Pointer to the shared network data (+0C = pool of connections)", CODE),
    ("bs_MouseState", 0xA1F7CC, "hex32", "Mouse input (16 bytes)", CODE),
    ("bs_FightKeyTable", 0x8A8280, "hex32", "Key table used by the fight", CODE),
    ("bs_pSoundManager", 0x9F3710, "ptr", "Pointer to the sound manager", OK),
    ("bs_SoundFadeList", 0x9EA7E8, "hex32", "Running sound fades: first (then last, count)", OK),
    ("bs_VoiceSlots", 0xA1DB70, "ptr", "Character voice lines: 32 slots of 18 hex bytes", OK),
    ("bs_RefCountLock", 0xA1DEF0, "hex32", "Lock for every reference count", OK),
    ("bs_SoundDataLock", 0xA1F040, "hex32", "Lock for the sound play counts", CODE),
    ("bs_pHeapManager", 0x9F3718, "ptr", "Pointer to the heap manager", OK),
    ("bs_pWglAdapter", 0x9F371C, "ptr", "Pointer to RWglAdapter (graphics)", CODE),
    ("bs_CrtHeap", 0x9F0838, "hex32", "CRT heap handle", OK),
    ("bs_VertexBufferList", 0x9E235C, "ptr", "Newest RVertexBuffer", OK),
    ("bs_IndexBufferList", 0x9E2368, "ptr", "Newest RIndexBuffer", OK),
    ("bs_glDeleteBuffers", 0x9F3CEC, "ptr", "Function pointer: glDeleteBuffers", OK),
    ("bs_glGenBuffers", 0x9F3CF0, "ptr", "Function pointer: glGenBuffers", OK),
    ("bs_glBindBuffer", 0x9F3CF4, "ptr", "Function pointer: glBindBuffer", CODE),
    ("bs_glBufferData", 0x9F3CE8, "ptr", "Function pointer: glBufferData", CODE),
    ("bs_glBufferSubData", 0x9F3CE4, "ptr", "Function pointer: glBufferSubData", CODE),
    ("bs_CharacterTable", 0x9BDB04, "ptr", "Character table: B0 hex bytes per id (+10 = max health)", CODE),
    ("bs_GameModeNames", 0x88F750, "ptr", "Game mode names (8 bytes per id)", CODE),
]

# ---------------------------------------------------------------- functions
# (symbol, address, description, level), by group

FUNCTIONS = {
    "Game loop": [
        ("bs_AppFrame", 0x6B2830, "One drawn frame; holds the 60 Hz tick loop", OK),
        ("bs_GameTick", 0x491720, "GameApp tick: one step of the whole game", OK),
        ("bs_GameInterpolate", 0x492340, "GameApp interpolation before drawing", CODE),
        ("bs_GameDraw", 0x492400, "GameApp draw", CODE),
        ("bs_PresentFrame", 0x702B50, "Shows the frame (the only SwapBuffers call)", OK),
        ("bs_WindowMessages", 0x701AC0, "Window message loop", CODE),
    ],
    "Match": [
        ("bs_MatchStart", 0x4DA290, "Match start; also seeds random generator B", OK),
        ("bs_MatchTick", 0x4DBC50, "LGameMode_battle tick", CODE),
        ("bs_MatchEnd", 0x4DB850, "Match end", CODE),
        ("bs_GetBattle", 0x48D630, "Gets the battle object; ecx = context, stack = out pointer", CODE),
        ("bs_GetRoundsWon", 0x4B8F80, "Gets a player's rounds won", CODE),
        ("bs_HudInit", 0x4B6670, "Sets up the HUD values", CODE),
        ("bs_HudUpdate", 0x4B6B10, "Copies fighter values to the HUD each tick", CODE),
        ("bs_ReplayRecordInput", 0x497E80, "Replay: records a player's input", CODE),
        ("bs_ReplayGetInput", 0x498810, "Replay: gets a recorded input; stack = player, out pointer", CODE),
        ("bs_ReplayOpen", 0x4985F0, "Replay: opens a recorded round; stack = index, header or 0", CODE),
        ("bs_ReplayStartReading", 0x4986C0, "Replay: starts reading (cdecl)", CODE),
        ("bs_ReplayNextInput", 0x4988A0, "Replay: goes to the next input; stack = player", CODE),
        ("bs_ReplayClear", 0x498A40, "Replay: frees all recorded rounds (cdecl)", CODE),
        ("bs_RegisterObject", 0x638C90, "Puts an object in the first free slot of the object table", CODE),
        ("bs_CreateObject", 0x63A640, "Creates a fight object; ecx = class id 0 to 6D hex", CODE),
    ],
    "Fighter (ecx = fighter)": [
        ("bs_FighterConstruct", 0x5AF4D0, "LCharacter constructor", CODE),
        ("bs_FighterUpdate", 0x5AEC70, "Update, once per fighter per tick", OK),
        ("bs_FighterInput", 0x5ACA30, "Reads the fighter's input for this tick", OK),
        ("bs_FighterCpuInput", 0x5C3220, "CPU input", CODE),
        ("bs_FighterReset", 0x5B00E0, "Sets health and gauges to their start values", CODE),
        ("bs_SetHealth", 0x6351B0, "Set health; stack = value (16-bit), callee cleans 4 bytes", CODE),
        ("bs_GetHealth", 0x6351F0, "Get health in ax", CODE),
        ("bs_AddHealth", 0x635200, "Add health; negative = damage", CODE),
        ("bs_SetRecoverable1", 0x6353D0, "Set recoverable health", CODE),
        ("bs_AddRecoverable", 0x635410, "Add recoverable health", CODE),
        ("bs_SetRecoverable2", 0x6355C0, "Set recoverable health (second version)", CODE),
        ("bs_HealthRatio", 0x635610, "Get health / max health", CODE),
        ("bs_SetGauge", 0x635670, "Set skill gauge", CODE),
        ("bs_GetGauge1", 0x6356A0, "Get skill gauge", CODE),
        ("bs_GetGauge2", 0x6356B0, "Get skill gauge (second version)", CODE),
        ("bs_AddGauge", 0x6356F0, "Add to the skill gauge", CODE),
    ],
    "Input": [
        ("bs_InputUpdate", 0x6C2530, "Reads every device; ecx = input manager", OK),
        ("bs_ReadButtons", 0x670910, "Fight buttons; ecx = device, edx = key table, stack = out (held, pressed, released)", OK),
        ("bs_FillInputBuffer", 0x670C50, "Fills a fighter's input buffer", CODE),
        ("bs_PlayerDevice", 0x595170, "Device a player uses; ecx = player 0 or 1", OK),
        ("bs_DevicePoll", 0x6CB1B0, "Reads the live keys and joystick of an RDeviceImpl", OK),
        ("bs_JoystickRead", 0x6CA930, "Reads a joystick; gives up on it after one failure", CODE),
        ("bs_JoystickRefresh", 0x6CAD10, "Looks for a joystick again; ecx = RDeviceImpl. Sleeps 17 ms", CODE),
        ("bs_RawInputPoll", 0x6FFF30, "Reads the raw button mask of an RDefaultInput", CODE),
        ("bs_RescanControllers", 0x4A89F0, "Looks for controllers again (the game's F5 key)", CODE),
        ("bs_UpdateDevice", 0x6CA560, "Works out held, pressed, released and repeat; ecx = device", CODE),
    ],
    "Online play": [
        ("bs_SessionTick", 0x5979F0, "Runs before each tick (cdecl); returns 0 = wait for the other player", OK),
        ("bs_NetThreadStep", 0x5A5930, "One step of the network thread; ecx = NetPlayManager", CODE),
        ("bs_StreamSend", 0x5A78F0, "Spectators: sending step; ecx = NetPlayManager, stack = session", CODE),
        ("bs_StreamReceive", 0x5A7BB0, "Spectators: receiving step; pauses with fewer than 60 inputs waiting", CODE),
        ("bs_RoomCreateForm", 0x512A60, "Room screen: the create-room form", CODE),
        ("bs_NetThread", 0x5A5B40, "The network thread's loop", CODE),
        ("bs_NetConnectionCreate", 0x69CDA0, "Makes a SteamP2PSession in the shared pool", CODE),
        ("bs_NetConnectionFree", 0x6C57C0, "Gives a SteamP2PSession back to the pool", CODE),
        ("bs_NetSendInput", 0x5974B0, "Reads the local player's buttons and queues them", CODE),
        ("bs_NetTakeInputs", 0x596CC0, "Takes every player's input for the next frame", CODE),
        ("bs_NetResetCounters", 0x5955F0, "Resets the frame counters", CODE),
        ("bs_NetSyncStart", 0x594DC0, "Synchronized start; seeds the random numbers", CODE),
        ("bs_NetLocalPlayer", 0x593220, "Own player number; ecx = session (players). FF = spectator", CODE),
        ("bs_NetRequestRoundOver", 0x5964A0, "Requests the end of the round", CODE),
        ("bs_NetRequestLeave", 0x692440, "Requests to leave", CODE),
        ("bs_NetStateMachine", 0x5A44C0, "Acts on the requests", CODE),
        ("bs_NetBeginEnd", 0x596AA0, "Starts the end of the online section", CODE),
        ("bs_NetPollEnd", 0x692230, "Checks whether the other side is done too", CODE),
        ("bs_RoomInit", 0x506E90, "Room screen: init", CODE),
        ("bs_RoomTick", 0x5084B0, "Room screen: tick", CODE),
        ("bs_RoomExit", 0x508480, "Room screen: exit", CODE),
        ("bs_RoomSessionStep", 0x50C690, "Room screen: session step; returns whether the menu takes input", CODE),
    ],
    "Random numbers (ecx = generator)": [
        ("bs_RngSeed", 0x74F6C0, "Seed(x, y, z, w)", OK),
        ("bs_RngNext", 0x74F750, "Next 32-bit number", OK),
        ("bs_RngFloat24", 0x74F800, "Random float (vtable +24, used by the fight)", OK),
        ("bs_RngFloat2C", 0x74F790, "Random float (vtable +2C, used by effects)", OK),
        ("bs_RngFloat30", 0x74F880, "Random float (vtable +30)", OK),
    ],
    "Sound": [
        ("bs_PlaySound", 0x6F5D50, "Play; ecx = sound manager, xmm3 = volume, stack = channel, data, loop, unused", OK),
        ("bs_VoiceStop", 0x6FE590, "Stops a voice; ecx = voice, one unused stack argument", CODE),
        ("bs_VoiceUpdate", 0x6FE910, "Voice update each frame; ecx = voice", OK),
        ("bs_VoiceEndFades", 0x758940, "Ends a voice's fades; ecx = voice", CODE),
        ("bs_CharacterLine", 0x698B60, "Plays a character's voice line", CODE),
        ("bs_CharacterLineByIndex", 0x698A00, "Plays a character's voice line by index", CODE),
        ("bs_LinePlaying", 0x698E10, "Whether a fighter's line still plays; the end of a round waits for it", OK),
    ],
    "Memory and graphics": [
        ("bs_UpdateSprite", 0x66F110, "Updates a sprite while drawing; ecx = sprite", OK),
        ("bs_UnpackSprite", 0x48BAE0, "Unpacks a frame; ecx = file, stack = texture, frame, palette", OK),
        ("bs_UploadTexture", 0x6AA2D0, "Sends a texture if it changed; ecx = RTexture", OK),
        ("bs_ClearTexture", 0x6AA410, "Clears a texture's pixels; ecx = RTexture", CODE),
        ("bs_CrtMalloc", 0x7FA430, "malloc (cdecl)", OK),
        ("bs_CrtFree", 0x7FA42B, "free (cdecl)", OK),
        ("bs_FixedHeapAlloc", 0x6FF6D0, "RFixedSizeHeap alloc(size, align)", OK),
        ("bs_FixedHeapFree", 0x6FF780, "RFixedSizeHeap free(ptr)", OK),
        ("bs_FreeHeapAlloc", 0x6FFB50, "RFreeSizeHeap alloc(size, align)", OK),
        ("bs_MemBlockDelete", 0x6A4050, "Frees an RMemBlock's object; ecx = its memory", CODE),
        ("bs_FreeHeapFree", 0x6FFBB0, "RFreeSizeHeap free(ptr)", OK),
        ("bs_Draw2dBatch", 0x73DCC0, "Uploads and binds a batch of 2D quads", OK),
        ("bs_UploadBuffer", 0x7249C0, "Uploads a vertex or index buffer", CODE),
    ],
}

# (symbol, address, class)
VTABLES = [
    ("bs_vt_GameApp", 0x93F320, "GameApp"),
    ("bs_vt_GameMode_battle", 0x9441C4, "LGameMode_battle"),
    ("bs_vt_GameMode_room", 0x9440D8, "LGameMode_onlineMode_room"),
    ("bs_vt_NetPlayManager", 0x9563F0, "NetPlayManager"),
    ("bs_vt_SteamP2PSession", 0x97BF1C, "SteamP2PSession"),
    ("bs_vt_DeviceImpl", 0x964A24, "input::DeviceImpl"),
    ("bs_vt_RDefaultInput", 0x963A88, "RDefaultInput"),
    ("bs_vt_RTexture", 0x963E74, "RTexture"),
    ("bs_vt_Battle", 0x941BB4, "GameStatManager, the battle object"),
    ("bs_vt_LCharacter", 0x956460, "LCharacter, base class of every fighter"),
    ("bs_vt_RRandomXor32", 0x964828, "RRandomXor32"),
    ("bs_vt_RSoundData", 0x965270, "RSoundData"),
    ("bs_vt_RFixedSizeHeap", 0x966400, "RFixedSizeHeap"),
    ("bs_vt_RFreeSizeHeap", 0x966444, "RFreeSizeHeap"),
]

# ---------------------------------------------------------------- texts

COMMENTS = """Blade Strangers (Steam) - addresses for modders

BUILD
game.exe, 7,033,944 bytes, dated 2021-03-30 (32-bit).
Any other build needs new addresses. The table's script warns if the code doesn't match.

USE
1. Start the game and wait for the title screen. The game's copy protection checks for debuggers during startup.
2. Attach Cheat Engine to game.exe, then open this table.
3. Allow the table's Lua script. It finds the two fighters and names the known functions.
Linux: Cheat Engine must run in the game's own Proton prefix, for example
   protontricks-launch --appid 565170 cheatengine.exe

COLORS
Green   confirmed in the running game
Black   read from the game's code, not tested in game yet
Gray    the address is right, but the meaning is a guess

FIGHTERS
Fighters have no fixed pointer chain. The battle object keeps a handle for each one:
   battle  = [[game.exe+5F0860]+9E4]
   handle  = [battle + 9968 + 4EA8 * player]
   index   = (handle AND FFF) - 1
   fighter = [game.exe+5F1538 + 4 * index], valid if [game.exe+5F2538 + 4 * index] = handle >> 12
The script repeats this 10 times a second and stores the results at bs_p1 and bs_p2, so [bs_p1]+1BDA is P1's health.
Without the script, use the group "HUD values". It works by plain pointers, but the game overwrites it every tick.

Projectiles and other fight objects are in the same object table. Tick "List fight objects" to print them all with their class names.

BUTTON BITS (input devices)
0002 Unique Action, 0004 Skill, 0008 Light, 0010 Heavy
2000 Up, 4000 Down, 8000 Left, 10000 Right

ONLINE PLAY
The game waits for both players' inputs before each tick (delay-based). [game.exe+5F091C] is the session object.
Every round is its own synchronized section: +1A becomes 1, then +1C, and +2A when it ends.
A session has 4 member records: 2 fighters and up to 2 spectators. Spectators play a replay that arrives during the match.

STRUCTURES
In Memory View, Tools > Dissect data/structures has BS_Fighter, BS_Battle and others.

Use changed values offline only. In an online match they put the two games out of step.

This file is generated by build_table.py. Change that file, not this one.
"""

LUA = r"""-- Blade Strangers helper, generated by build_table.py.
-- Finds P1 and P2 ten times a second and names the known addresses.
if bsTimer then bsTimer.destroy(); bsTimer = nil end

local SYMBOLS = {
@SYMBOLS@
}

local MAX_OBJECTS = 1024
local readyPid, warnedPid, storage

-- The game's code is encrypted on disk, so this also fails until the game has started up.
local function rightBuild(base)
  local b = readBytes(base + 0x3F2040, 5, true)
  return b and b[1] == 0xE8 and b[2] == 0x39 and b[3] == 0x09 and b[4] == 0 and b[5] == 0
end

local function setSymbol(name, address)
  pcall(unregisterSymbol, name)
  registerSymbol(name, address, true)
end

local function objectFromHandle(base, handle)
  if not handle or handle & 0xFFF == 0 then return 0 end
  local index = (handle & 0xFFF) - 1
  if index >= MAX_OBJECTS then return 0 end
  local generation = readInteger(base + 0x5F2538 + 4 * index)
  if not generation or generation & 0xFFFFFFFF ~= (handle & 0xFFFFFFFF) >> 12 then return 0 end
  return (readInteger(base + 0x5F1538 + 4 * index) or 0) & 0xFFFFFFFF
end

local function gameBase()
  if (process or ''):lower() ~= 'game.exe' then return nil end
  return getAddressSafe('game.exe')
end

-- Player 0 or 1. Returns 0 outside a match.
function bsFighter(player)
  local base = gameBase()
  local context = base and readInteger(base + 0x5F0860) or 0
  local battle = context ~= 0 and readInteger(context + 0x9E4) or 0
  if battle == 0 then return 0 end
  return objectFromHandle(base, readInteger(battle + 0x9968 + 0x4EA8 * player))
end

-- The class name from the game's RTTI, or nil.
function bsClassName(object)
  local vtable = readInteger(object)
  local locator = vtable and readInteger(vtable - 4)
  local descriptor = locator and readInteger(locator + 12)
  local name = descriptor and readString(descriptor + 8, 128)
  return name and name:match('^%.%?AV(.-)@@')
end

-- Prints every object in the fight's object table.
function bsListObjects()
  local base = gameBase()
  if not base then print('Attach to game.exe first.') return end
  local count = 0
  for index = 0, MAX_OBJECTS - 1 do
    local object = readInteger(base + 0x5F1538 + 4 * index)
    if object and object ~= 0 then
      count = count + 1
      print(string.format('%4d  %08X  %s', index, object, bsClassName(object) or '?'))
    end
  end
  print(count .. ' objects')
end

local function refreshRecords()
  local list = getAddressList()
  for i = 0, list.Count - 1 do list[i].reinterpret() end
end

local function setUp(pid, base)
  storage = allocateMemory(16)
  if not storage then return false end
  writeInteger(storage, 0)
  writeInteger(storage + 4, 0)
  for _, s in ipairs(SYMBOLS) do setSymbol(s[1], base + s[2]) end
  setSymbol('bs_p1', storage)
  setSymbol('bs_p2', storage + 4)
  readyPid = pid
  refreshRecords()
  return true
end

local function update()
  local pid = getOpenedProcessID()
  local base = pid ~= 0 and gameBase()
  if not base then return end
  if pid ~= readyPid then
    if not rightBuild(base) then
      if pid ~= warnedPid then
        warnedPid = pid
        print('Blade Strangers table: the code of game.exe does not match. Either the game is still starting, or this is another build and the addresses are wrong.')
      end
      return
    end
    if not setUp(pid, base) then return end
  end
  for player = 0, 1 do writeInteger(storage + 4 * player, bsFighter(player)) end
end

bsTimer = createTimer(nil, false)
bsTimer.Interval = 100
bsTimer.OnTimer = update
bsTimer.Enabled = true
"""

LIST_SCRIPT = """{$lua}
if syntaxcheck then return end
[ENABLE]
bsListObjects()
[DISABLE]
"""

# ---------------------------------------------------------------- generator

# type -> (Cheat Engine type, size, display method, show as hex, show as signed)
TYPES = {
    "byte": ("Byte", 1, "unsigned integer", 0, 0),
    "word": ("2 Bytes", 2, "unsigned integer", 0, 0),
    "sword": ("2 Bytes", 2, "signed integer", 0, 1),
    "dword": ("4 Bytes", 4, "unsigned integer", 0, 0),
    "sdword": ("4 Bytes", 4, "signed integer", 0, 1),
    "qword": ("8 Bytes", 8, "unsigned integer", 0, 0),
    "hex8": ("Byte", 1, "hexadecimal", 1, 0),
    "hex16": ("2 Bytes", 2, "hexadecimal", 1, 0),
    "hex32": ("4 Bytes", 4, "hexadecimal", 1, 0),
    "float": ("Float", 4, "unsigned integer", 0, 0),
    "ptr": ("4 Bytes", 4, "hexadecimal", 1, 0),
}


def module(address):
    return f"game.exe+{address - BASE:X}"


class Table:
    def __init__(self):
        self.root = ET.Element("CheatTable", CheatEngineTableVersion="42")
        self.entries = ET.SubElement(self.root, "CheatEntries")
        self.next_id = 0

    def _entry(self, parent, description, color=None):
        e = ET.SubElement(parent, "CheatEntry")
        ET.SubElement(e, "ID").text = str(self.next_id)
        self.next_id += 1
        ET.SubElement(e, "Description").text = f'"{description}"'
        if color:
            ET.SubElement(e, "Color").text = color
        return e

    def group(self, parent, description):
        """Returns the element to put the group's entries in."""
        e = self._entry(parent, description, "800000")
        ET.SubElement(e, "Options", moHideChildren="1", moAllowManualCollapseAndExpand="1")
        ET.SubElement(e, "GroupHeader").text = "1"
        return ET.SubElement(e, "CheatEntries")

    def value(self, parent, description, kind, level, address, offsets=(), names=None):
        """offsets in the order they are followed: [[address]+a]+b is (a, b)."""
        ce_type, _, _, show_hex, signed = TYPES[kind]
        e = self._entry(parent, description, COLORS[level])
        if names:
            ET.SubElement(e, "DropDownList", DisplayValueAsItem="1").text = "\n".join(
                f"{k}:{v}" for k, v in names.items())
        ET.SubElement(e, "ShowAsHex").text = str(show_hex)
        ET.SubElement(e, "ShowAsSigned").text = str(signed)
        ET.SubElement(e, "VariableType").text = ce_type
        ET.SubElement(e, "Address").text = address
        if offsets:
            o = ET.SubElement(e, "Offsets")
            for x in reversed(offsets):  # Cheat Engine lists the last offset first
                ET.SubElement(o, "Offset").text = f"{x:X}"

    def fields(self, parent, fields, address, offsets=(), add=0):
        for offset, kind, description, level, *option in fields:
            names = option[0] if option and isinstance(option[0], dict) else None
            self.value(parent, description, kind, level, address, (*offsets, offset + add), names)

    def code(self, parent, description, level, address):
        e = self._entry(parent, description, COLORS[level])
        ET.SubElement(e, "ShowAsHex").text = "1"
        ET.SubElement(e, "VariableType").text = "Array of byte"
        ET.SubElement(e, "ByteLength").text = "8"
        ET.SubElement(e, "Address").text = module(address)

    def script(self, parent, description, text):
        e = self._entry(parent, description)
        ET.SubElement(e, "VariableType").text = "Auto Assembler Script"
        ET.SubElement(e, "AssemblerScript").text = text


def all_symbols():
    for name, address, *_ in GLOBALS:
        yield name, address
    for group in FUNCTIONS.values():
        for name, address, *_ in group:
            yield name, address
    for name, address, _ in VTABLES:
        yield name, address


def build():
    t = Table()
    top = t.entries
    context, round_ptr = module(0x9F0860), module(0x9F08EC)
    sound, inputs = module(0x9F3710), module(0x9F36D8)

    for p in (0, 1):
        g = t.group(top, f"P{p+1} fighter (needs the table's script)")
        t.fields(g, FIGHTER, f"bs_p{p+1}")
    g = t.group(top, "Round")
    t.fields(g, ROUND, round_ptr)
    g = t.group(top, "Battle")
    t.fields(g, CONTEXT, context)
    t.fields(g, BATTLE, context, (0x9E4,))
    for p in (0, 1):
        t.fields(t.group(g, f"P{p+1} setup"), PLAYER_SETUP, context, (0x9E4,), p * PLAYER_STRIDE)
    g = t.group(top, "HUD values (no script needed; the game rewrites them every tick)")
    for p in (0, 1):
        t.fields(t.group(g, f"P{p+1} HUD"), HUD, context, (0x9E4,), HUD_START + p * HUD_STRIDE)

    t.script(top, "List fight objects: tick to print fighters, projectiles and others", LIST_SCRIPT)

    g = t.group(top, "Random numbers")
    for name, address in (("Generator B (the fight)", 0x9E243C), ("Generator A (effects, menus)", 0x9E2428)):
        sub = t.group(g, name)
        for offset, kind, description, level in RNG:
            t.value(sub, description, kind, level, module(address + offset))
    g = t.group(top, "Input devices")
    for d in range(8):
        name = {0: " (keyboard)", 1: " (first controller)"}.get(d, "")
        t.fields(t.group(g, f"Device {d}{name}"), DEVICE, inputs, (0x24 + 4 * d,))
    g = t.group(top, "Joysticks (rebindable buttons)")
    for i in range(4):
        t.fields(t.group(g, f"Joystick {i}"), JOYSTICK, inputs, (0x84, 4 * i, 0xC))
    g = t.group(top, "Online session")
    t.fields(g, NET, module(0x9F091C))
    t.fields(t.group(g, "State and requests"), NET_COM_DATA, module(0x9F091C), (0,))
    t.fields(t.group(g, "Players"), NET_PLAYERS, module(0x9F091C), (4,))
    t.fields(t.group(g, "NetPlayManager and stream to spectators"), NET_MANAGER, module(0x9F0924))
    g = t.group(top, "Replay")
    for title, offset in (("Round being recorded", 0xC28), ("Round being played back", 0xC2C)):
        t.fields(t.group(g, title), REPLAY_ROUND, context, (offset,))
    g = t.group(top, "Sound")
    for title, start in (("Voice playing on each channel", 0x08), ("All 32 voices", 0x88)):
        sub = t.group(g, title)
        for i in range(32):
            t.value(sub, f"{'Channel' if start == 8 else 'Voice'} {i}", "ptr", CODE, sound, (start + 4 * i,))
    sub = t.group(g, "Character voice line slots (sound data, 0 = free)")
    for i in range(32):
        t.value(sub, f"Slot {i}", "ptr", OK, module(0xA1DB70 + 0x18 * i))
    g = t.group(top, "Engine")
    t.value(g, "Tick counter (60 per second)", "dword", OK, module(0x9F36AC), (0x50,))
    g = t.group(top, "Max health per character")
    for i, name in CHARACTERS.items():
        t.value(g, name, "dword", CODE, module(0x9BDB04 + 0xB0 * i + 0x10))

    g = t.group(top, "Global addresses")
    for name, address, kind, description, level in GLOBALS:
        t.value(g, f"{description} - {name}", kind, level, module(address))
    g = t.group(top, "Functions (right-click: Disassemble this memory region)")
    for title, functions in FUNCTIONS.items():
        sub = t.group(g, title)
        for name, address, description, level in functions:
            t.code(sub, f"{description} - {name}", level, address)

    symbols = ET.SubElement(t.root, "UserdefinedSymbols")
    for name, address in all_symbols():
        e = ET.SubElement(symbols, "SymbolEntry")
        ET.SubElement(e, "Name").text = name
        ET.SubElement(e, "Address").text = module(address)

    structures = ET.SubElement(t.root, "Structures", StructVersion="2")
    for name, fields in STRUCTURES.items():
        s = ET.SubElement(structures, "Structure", Name=name, AutoFill="0", AutoCreate="1", DefaultHex="0",
                          AutoDestroy="0", DoNotSaveLocal="0", RLECompression="0", AutoCreateStructsize="4096")
        elements = ET.SubElement(s, "Elements")
        for offset, kind, description, level, *option in sorted(fields, key=lambda f: f[0]):
            ce_type, size, display, *_ = TYPES[kind]
            note = "" if level == OK else f" ({level})"
            e = ET.SubElement(elements, "Element", Offset=str(offset), Description=description + note,
                              Vartype="Pointer" if kind == "ptr" else ce_type, Bytesize=str(size),
                              OffsetHex=f"{offset:08X}", DisplayMethod=display)
            if kind == "ptr" and option:
                e.set("ChildStruct", option[0])

    ET.SubElement(t.root, "Comments").text = COMMENTS
    lua_symbols = "\n".join(f"  {{'{n}', 0x{a - BASE:X}}}," for n, a in all_symbols())
    ET.SubElement(t.root, "LuaScript").text = LUA.replace("@SYMBOLS@", lua_symbols)
    return t


def check(path):
    """Checks every address against a decrypted game.exe. Returns a list of problems."""
    d = Path(path).read_bytes()
    pe = struct.unpack_from("<I", d, 0x3C)[0]
    count, opt = struct.unpack_from("<H", d, pe + 6)[0], struct.unpack_from("<H", d, pe + 20)[0]
    sections = {}
    for i in range(count):
        name, vsize, rva, rsize, raw = struct.unpack_from("<8sIIII", d, pe + 24 + opt + 40 * i)
        sections[name.rstrip(b"\0").decode()] = (BASE + rva, max(vsize, rsize), raw, rsize)

    def where(address):
        return next((n for n, (a, s, *_) in sections.items() if a <= address < a + s), None)

    text_at, _, raw, size = sections[".text"]
    text = d[raw:raw + size]
    if text[0x7F2040 - text_at:][:5] != bytes.fromhex("E839090000"):
        return ["this is not the decrypted game.exe of the supported build"]
    called = set()
    at = text.find(b"\xE8")
    while 0 <= at <= len(text) - 5:
        called.add(text_at + at + 5 + struct.unpack_from("<i", text, at + 1)[0])
        at = text.find(b"\xE8", at + 1)
    problems = []
    for group in FUNCTIONS.values():
        for name, address, *_ in group:
            if where(address) != ".text":
                problems.append(f"{name}: {address:X} is not in the code")
            elif (address not in called and struct.pack("<I", address) not in d
                  and (address % 16 or text[address - text_at - 1] != 0xCC)):  # padding before an aligned start
                problems.append(f"{name}: nothing calls or points to {address:X}, so it may not be a function start")
    for name, address, *_ in GLOBALS:
        if where(address) not in (".rdata", ".data"):
            problems.append(f"{name}: {address:X} is not in the data")
        elif struct.pack("<I", address) not in text:
            problems.append(f"{name}: no code uses {address:X}")
    for name, address, _ in VTABLES:
        if where(address) != ".rdata" or struct.pack("<I", address) not in text:
            problems.append(f"{name}: {address:X} is not a vtable used by the code")
    return problems


def check_names():
    """Mistakes that would make Cheat Engine load the table wrongly."""
    problems, seen = [], set()
    for name, _ in all_symbols():
        if name in seen:
            problems.append(f"{name} is listed twice")
        seen.add(name)
    for structure, fields in STRUCTURES.items():
        for _, kind, description, _, *option in fields:
            if kind == "ptr" and option and option[0] not in STRUCTURES:
                problems.append(f"{structure}, {description}: no structure called {option[0]}")
    return problems


def main():
    parser = argparse.ArgumentParser(description="Builds BladeStrangers.CT.")
    parser.add_argument("--check", metavar="EXE", help="decrypted game.exe to check the addresses against")
    parser.add_argument("--out", type=Path, default=Path(__file__).with_name("BladeStrangers.CT"))
    args = parser.parse_args()
    problems = check_names() + (check(args.check) if args.check else [])
    if problems:
        sys.exit("\n".join(problems))
    table = build()
    ET.indent(table.root)
    ET.ElementTree(table.root).write(args.out, encoding="utf-8", xml_declaration=True)
    print(f"{args.out}: {table.next_id} entries, {sum(1 for _ in all_symbols())} symbols, "
          f"{len(STRUCTURES)} structures" + (", addresses checked" if args.check else ""))


if __name__ == "__main__":
    main()

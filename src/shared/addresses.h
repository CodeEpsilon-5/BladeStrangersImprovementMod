#pragma once
// Everything we know about game.exe, as RVAs (Ghidra address minus 0x400000).
// Build: Steam release, game.exe 7,033,944 bytes, PE timestamp 2021-03-30.
// See docs/findings.md for how each one was found and how sure we are.
#include <array>
#include <cstdint>

namespace bsr::addr {

constexpr uint32_t kCodeBegin = 0x1000, kCodeEnd = 0x44E000;  // .text; .rdata starts where it ends
constexpr uint32_t kImageSize = 0x6EC000;                     // all of game.exe in memory
constexpr uint32_t kLowestAddress = 0x10000;                  // nothing is ever mapped below this

// The original entry point, after SteamStub has decrypted .text. We wait until these
// bytes appear before hooking anything (at DllMain time the code is still encrypted).
constexpr uint32_t kOriginalEntry = 0x3F2040;
constexpr std::array<uint8_t, 5> kOriginalEntryBytes = {0xE8, 0x39, 0x09, 0x00, 0x00};

// RRandomXor32 (xorshift128). Two global instances; state is 4 dwords at +4..+0x10.
constexpr uint32_t kRngA = 0x5E2428;        // pointer to it kept at kRngAPtr
constexpr uint32_t kRngState = 4, kRngStateSize = 16;  // before it is the vtable, an address
// Object table: 1024 object pointers (0 = free), then (+0x1000) the generation of each. A handle
// is generation << 12 | (slot + 1); an object keeps its own at +4, its position at +0x5C.
constexpr uint32_t kObjectTable = 0x5F1538;
constexpr uint32_t kObjectSlots = 1024;
constexpr uint32_t kObjectPositionSize = 12;
constexpr uint32_t kObjectPosition = 0x5C;  // x, y, z floats
constexpr uint32_t kBattleModePtr = 0x5F08EC;  // LGameMode_battle, 0 outside a match
constexpr uint32_t kBattleState = 0x20;        // docs/rematch.md; 0x11 is the fight itself
constexpr uint32_t kBattleIntro = 9;          // the first state of a round with a picture
constexpr uint32_t kBattleWaiting = 13;       // the fighters are there, but the round hasn't begun
constexpr uint32_t kBattleFight = 17;
constexpr uint32_t kBattleRoundOver = 23;     // waits for the winner's line; the later states take the round down
constexpr uint32_t kBattleReplayRound = 0x234;  // which recorded round it plays back
constexpr uint32_t kBattleRoundSize = 12;
constexpr uint32_t kBattleRound = 0x50;        // +0x50 round, +0x58 timer in ticks, +0x74 result
constexpr uint32_t kRngB = 0x5E243C;        // pointer to it kept at kRngBPtr
constexpr uint32_t kRngAPtr = 0x5F36F0;     // 168 code references
constexpr uint32_t kRngBPtr = 0x5F36EC;     // 593 code references
constexpr uint32_t kRngNext = 0x34F750;     // vtable +0x20, uint32 next()
constexpr uint32_t kRngFloat24 = 0x34F800;  // vtable +0x24
constexpr uint32_t kRngFloat2C = 0x34F790;  // vtable +0x2C
constexpr uint32_t kRngFloat30 = 0x34F880;  // vtable +0x30
constexpr uint32_t kRngSeed = 0x34F6C0;     // vtable +0x18, seed(x, y, z, w)

// The game's statically linked CRT malloc/free (cdecl).
constexpr uint32_t kCrtMalloc = 0x3FA430;
constexpr uint32_t kCrtFree = 0x3FA42B;
constexpr uint32_t kRefCountLock = 0x61DEF0;  // CRITICAL_SECTION guarding every RObject refcount (+4)
constexpr uint32_t kSoundDataLock = 0x61F040;  // CRITICAL_SECTION guarding RSoundData play counters
// Running sound fades: list head, tail (1 = end) and count. Nodes: +4 next, +8 previous,
// +0xC voice, +0x10 finished. Walked every frame at 0x6B2A40 under the sound lock.
constexpr uint32_t kSoundFadeList = 0x5EA7E8;
constexpr uint32_t kSoundVoicesOffset = 0x88;  // sound manager: 32 voice pointers
constexpr uint32_t kSoundVoiceCount = 32;
constexpr uint32_t kSoundDataVtable = 0x565270;
constexpr uint32_t kSoundDataSize = 0x48, kSoundDataCounts = 0x3C, kSoundDataCountsSize = 8;
constexpr uint32_t kVoiceSize = 0x34, kVoiceStatePtr = 0x28;  // a voice, and in there its state or 0
constexpr uint32_t kVoiceStateSize = 0x38;
constexpr uint32_t kSoundDataInUse = 0x61F00C;  // how many RSoundData exist: a count of the pool they come from
// Character voice lines: 32 slots of 0x18 bytes, +0 = RSoundData. A slot is freed (0x697870)
// only when its sound's play count (+0x40) is 0; with no free slot a line isn't played (0x697B90).
constexpr uint32_t kVoiceSlots = 0x61DB70;
constexpr uint32_t kVoiceSlotSize = 0x18;
constexpr uint32_t kVoiceSlotCount = 32;
// play(ecx = sound manager, xmm3 = volume, channel, data, loop, unused), callee removes the 4
// arguments and drops one reference of data. Returns whether it played.
constexpr uint32_t kPlaySound = 0x2F5D50;
constexpr uint32_t kSoundChannelsOffset = 0x08;  // sound manager: a voice pointer per channel
constexpr uint32_t kSoundChannelCount = 32;
constexpr uint32_t kVoiceStop = 0x2FE590;        // fastcall(voice, -, unused)
constexpr uint32_t kVoiceStateDelete = 0x2FDE10;  // fastcall(state, -, unused): drops its data reference too
constexpr uint32_t kVoiceEndFades = 0x358940;    // fastcall(voice)
constexpr uint32_t kIatGetKeyboardState = 0x44E310;
// Per-frame voice update (ecx = voice, sound lock held). With voice state +0x30 set to 1 it
// destroys the XAudio voice and drops the voice's references: the game's own way to end a sound.
constexpr uint32_t kVoiceUpdate = 0x2FE910;
constexpr uint32_t kHeapManagerPtr = 0x5F3718;
constexpr uint32_t kInputManagerPtr = 0x5F36D8;
constexpr uint32_t kMouseState = 0x61F7CC;  // 16 bytes of input globals next to the devices
constexpr uint32_t kInputDevicesOffset = 0x24;  // 8 RDefaultInput pointers
constexpr uint32_t kDevicePressed = 0x14;       // in one of those: buttons that went down in the last read
constexpr uint32_t kDeviceReleased = 0x18;
constexpr uint32_t kDeviceHeld = 0x1B4;
constexpr uint32_t kInputHardwareOffset = 0x60;  // a list (start, end, capacity) per kind of keyboard, mouse or controller
constexpr uint32_t kHardwareKinds = 7;
constexpr uint32_t kHardwareListSize = 0x0C;
constexpr uint32_t kHardwareKeys = 0x0C;  // in an entry: what holds its keys, one byte per key each:
constexpr uint32_t kKeysHeld = 0x3E7;
constexpr uint32_t kKeysPressed = 0x4B6;
constexpr uint32_t kKeysReleased = 0x585;
// Fight input: (device, key table) -> held/pressed/released. Also polls rebound keys live.
constexpr uint32_t kReadButtons = 0x270910;
constexpr uint32_t kPlayerDevice = 0x195170;  // fastcall(player 0 or 1) -> the device it plays with
constexpr uint32_t kFightKeyTable = 0x4A8280;  // key table the fight passes to kReadButtons
constexpr uint32_t kCrtAbort = 0x3FEFF5;  // abort(): dlmalloc calls it on a bad free

// CRT heap: handle set during CRT startup; game.exe's imports for it.
constexpr uint32_t kCrtHeapHandle = 0x5F0838;
constexpr uint32_t kIatGlobalAlloc = 0x44E18C;
constexpr uint32_t kMainHeapSize = 0x6000000;  // the first of WinMain's four big GlobalAlloc calls, at 0x69B01C
constexpr uint32_t kIatGlobalFree = 0x44E190;
constexpr uint32_t kIatHeapAlloc = 0x44E084;
constexpr uint32_t kIatHeapFree = 0x44E088;
constexpr uint32_t kIatHeapReAlloc = 0x44E034;

// Engine heaps (vtables 0x966400 RFixedSizeHeap, 0x966444 RFreeSizeHeap).
// alloc(size, align) is vtable +4, free(ptr) +8, realloc(ptr, size, align) +0xC.
constexpr uint32_t kFixedHeapAlloc = 0x2FF6D0;
constexpr uint32_t kFixedHeapFree = 0x2FF780;
constexpr uint32_t kFixedHeapRealloc = 0x2FF7F0;
constexpr uint32_t kFreeHeapAlloc = 0x2FFB50;
constexpr uint32_t kFreeHeapFree = 0x2FFBB0;

// Sound manager: an object on WinMain's stack; pointer kept here. Every sound manager
// function holds the lock at +0x108 (seen in the voice-play function 0x6FDE70).
constexpr uint32_t kSoundManagerPtr = 0x5F3710;
constexpr uint32_t kSoundManagerLockOffset = 0x108;
constexpr uint32_t kIatDeleteCriticalSection = 0x44E0EC;
constexpr uint32_t kIatEnterCriticalSection = 0x44E0F0;
constexpr uint32_t kIatLeaveCriticalSection = 0x44E0F8;

// Presentation: the only SwapBuffers call in the game.
constexpr uint32_t kSwapBuffersFn = 0x302B50;
constexpr uint32_t kIatSleep = 0x44E164;
constexpr uint32_t kIatGlFlush = 0x44E234;  // once per frame, right before kSwapBuffersFn

// Input manager update: polls all devices once per logic tick (this = input manager).
constexpr uint32_t kInputUpdate = 0x2C2530;

// Game loop (confirmed: 60 ticks/s, fixed timestep, same thread as rendering).
constexpr uint32_t kAppFrame = 0x2B2830;     // per rendered frame; contains the tick loop
constexpr uint32_t kAppTick = 0x091720;      // GameApp vtable +0x1C, one logic step

// Input polling candidates (contain GetKeyboardState / joyGetPosEx calls).
constexpr uint32_t kKeyboardPollFn = 0x2CB1B0;
constexpr uint32_t kJoyPollFnA = 0x2CA930;
constexpr uint32_t kJoyPollFnB = 0x2CAD10;

// Joysticks (RDeviceImpl). The poll stops asking for good once kJoystickHasCaps is 0.
constexpr uint32_t kIatJoyGetPosEx = 0x44E3C4;
constexpr uint32_t kIatJoyGetDevCapsW = 0x44E3C8;
constexpr uint32_t kInputJoysticksOffset = 0x84;  // input manager: begin and end of the list; entry +0xC = device
constexpr uint32_t kJoystickId = 0x34;         // winmm joystick number
constexpr uint32_t kJoystickConnected = 0x38;  // byte
constexpr uint32_t kJoystickHasCaps = 0x39;    // byte
constexpr uint32_t kJoystickRefresh = 0x2CAD10;  // thiscall(device): asks again and reloads the caps

// Graphics buffers. The game keeps a copy of each buffer in its own memory, with "changed"
// flags that tell the drawing code to send it to the GPU.
constexpr uint32_t kVertexBufferList = 0x5E235C;  // newest RVertexBuffer; +0xC = next older, 1 = end
constexpr uint32_t kIndexBufferList = 0x5E2368;   // same for RIndexBuffer
constexpr uint32_t kDraw2dBatch = 0x33DCC0;       // thiscall(batch, shader): uploads and binds an R2dScreen's quads
constexpr uint32_t kGlDeleteBuffers = 0x5F3CEC;   // function pointer in .data
constexpr uint32_t kGlGenBuffers = 0x5F3CF0;      // same
constexpr uint32_t kIatGlBindTexture = 0x44E2D4;
constexpr uint32_t kUploadTexture = 0x2AA2D0;  // thiscall(RTexture): sends its pixels if they changed
// Sprites: each has a few textures per layer and unpacks the current frame into a free one.
// fastcall(fighter id): whether that fighter's line still plays. Only the end of a round asks.
constexpr uint32_t kLinePlaying = 0x298E10;
constexpr uint32_t kUpdateSprite = 0x26F110;   // thiscall(sprite), while drawing
constexpr uint32_t kUnpackSprite = 0x08BAE0;   // thiscall(file, texture, frame, palette): uses up a reference
constexpr uint32_t kClearTexture = 0x2AA410;   // thiscall(RTexture): all pixels 0
constexpr uint32_t kIatGlGenTextures = 0x44E2D8;
constexpr uint32_t kIatTimeGetTime = 0x44E3D4;
constexpr uint32_t kIatSwapBuffers = 0x44E00C;
constexpr uint32_t kIatGlDeleteTextures = 0x44E2C8;
constexpr uint32_t kIatGlGetError = 0x44E22C;
constexpr uint32_t kIatWglGetProcAddress = 0x44E254;
constexpr uint32_t kIatGlGetFloat = 0x44E2BC;
constexpr uint32_t kIatGlTexImage2D = 0x44E2CC;
constexpr uint32_t kIatGlTexSubImage2D = 0x44E2C4;

// The game's online session: one object that always exists (docs/findings.md, "Online play").
constexpr uint32_t kNetPtr = 0x5F091C;
constexpr uint32_t kNetSharedPtr = 0x61F7C0;     // the network code's shared things
constexpr uint32_t kNetSessionPool = 0x0C;       // there: the pool that SteamP2PSession objects are made in
constexpr uint32_t kPoolBlocks = 0x20, kPoolSize = 0x40;  // its newest block of objects, which starts with the next one
constexpr uint32_t kNetWorkerStep = 0x1A5930;    // thiscall(NetPlayManager), about once per tick on a thread of its own
constexpr uint32_t kNetWaitedTicks = 0x130A;     // 16 bits: how long it has been waiting for an input
constexpr uint32_t kNetWaitedTooLong = 0x708;    // after more than this it reports a connection error
constexpr uint32_t kNetSession = 0x18, kNetStarted = 0x1C;  // bytes
constexpr uint32_t kNetFrame = 0x1310;                      // the next frame to send an input for
constexpr uint32_t kNetDelay = 0x5BEE;                      // 16 bits, in ticks
constexpr uint32_t kSessionTick = 0x1979F0;                 // cdecl(): 0 = wait for the others
constexpr uint32_t kNetWaited = 0x19, kNetExchanging = 0x1A, kNetDelayChange = 0x1E, kNetEnding = 0x2A;  // bytes
constexpr uint32_t kNetLastTime = 0x0C;  // timeGetTime() of its last tick
constexpr uint32_t kNetObjectSize = 0x5D04;
constexpr uint32_t kObjectHeaderSize = 0x0C;  // of the engine's counted objects: vtable, reference count at +4, +8
// NetComData2 = [session]: what the fight and the netcode ask of each other.
constexpr uint32_t kNetState = 0x24, kNetRequest = 0x28;  // request: 0x11 = the round is over, 0x13 = leave
constexpr uint32_t kNetLocalPlayer = 0x193220;  // fastcall([session + 4]) -> 0 or 1, 0xFF for spectators
// The devices the fighters read online: 52 bytes of raw state, then kUpdateDevice works out
// held, pressed, released and repeat.
constexpr uint32_t kNetDevices = 0x1774, kNetDeviceSize = 0x378;
constexpr uint32_t kNetDeviceRaw = 0x318, kNetDeviceQueued = 0x374;
constexpr uint32_t kUpdateDevice = 0x2CA560;     // fastcall(device)
constexpr uint32_t kNetButtonTable = 0x49108C;   // 15 masks: the buttons that go over the network
// The session itself, [kNetPtr] + 4: who takes part in the match.
constexpr uint32_t kSessionMembers = 0x118, kMemberSize = 0xB0, kMemberCount = 4;  // +0 = Steam id
constexpr uint32_t kMemberPlayer = 0x08, kMemberRole = 0x10;  // bytes: 0 or 1, else 0xFF; the lowest two bits are the role
constexpr uint32_t kRoleFighter = 1, kRoleSpectator = 2;
constexpr uint32_t kMemberFlags = 0x14, kMemberGone = 0x4000000;
constexpr uint32_t kSessionSelf = 0x428;    // our own Steam id
constexpr uint32_t kSessionLock = 0x578;    // CRITICAL_SECTION
constexpr uint32_t kNoSteamId = 0x5D4820;   // what an empty entry holds
constexpr uint32_t kNetPlaybackWaits = 0x1D;  // byte: a spectator waits for more inputs
// The stream of inputs to spectators, docs/findings.md, "Spectators". NetPlayManager holds the
// position of the sender or receiver, and GameApp the recorded rounds.
constexpr uint32_t kNetPlayManagerPtr = 0x5F0924;
constexpr uint32_t kNetWorkerLock = 0x130;  // CRITICAL_SECTION in [[kNetSharedPtr] + 4]
constexpr uint32_t kStreamLock = 0x1C;      // CRITICAL_SECTION
constexpr uint32_t kStreamSession = 0x170;  // -> pointer to the session
constexpr uint32_t kStreamRound = 0x40C;    // index into the recorded rounds, -1 = none
constexpr uint32_t kStreamState = 0x414;
constexpr uint32_t kStreamStart = 1, kStreamOpening = 2, kStreamReading = 3, kStreamSending = 4;  // 5 = the last inputs
constexpr uint32_t kStreamSent = 0x420;     // -> how many inputs were sent or received
constexpr uint32_t kStreamBuffer = 0x8E8;   // the newest buffer; one is enough for a whole round
constexpr uint32_t kStreamBufferRoom = 0x418;  // inputs that fit
constexpr uint32_t kStreamBufferHeader = 0x18, kStreamInputSize = 40;
constexpr uint32_t kStreamBufferOwner = 0x08;  // in there: the RMemBlock that frees it
constexpr uint32_t kStreamStep = 0x1A78F0;  // thiscall(NetPlayManager, session), uses up a reference
// The matches and rooms that NetPlayManager takes part in, and what the network thread tells it.
constexpr uint32_t kOnConnection = 0x1A0A20;  // thiscall(NetPlayManager, event)
constexpr uint32_t kSessionList = 0x104, kSessionCount = 0x124;  // -> pairs of pointers, the second one to the session
constexpr uint32_t kSessionListLock = 0x328;  // CRITICAL_SECTION
constexpr uint32_t kSessionId = 0x88;         // Steam lobby id
constexpr uint32_t kEventKind = 0, kEventSessionId = 8;
constexpr uint32_t kEventConnected = 1, kEventDisconnected = 2;
constexpr uint32_t kMemBlockDelete = 0x2A4050;  // fastcall(memory of an RMemBlock)
constexpr uint32_t kMemBlocksInUse = 0x61DF9C;
constexpr uint32_t kMatchPointer = 0x9F4;  // GameApp
constexpr uint32_t kReplayRounds = 0xC1C;   // GameApp: begin and end of the list
constexpr uint32_t kReplayReading = 0xC2C;  // GameApp: the round being read
constexpr uint32_t kReplayOpen = 0x0985F0;  // stdcall(index, header or null)
constexpr uint32_t kReplayStartReading = 0x0986C0;  // cdecl
constexpr uint32_t kReplayNext = 0x0988A0;  // stdcall(player): to the next input
constexpr uint32_t kReplayMode = 0xC14;     // GameApp: 0 none, 1 records each round, 2 plays them back
constexpr uint32_t kReplayRecording = 0xC28;  // GameApp: the round being recorded
constexpr uint32_t kReplaySetMode = 0x098B30;  // stdcall(mode, screen after a playback or kNoScreen)
constexpr uint32_t kReplayClear = 0x098A40;   // cdecl(): frees all rounds
constexpr uint32_t kReplayNewRound = 0x097BF0;  // stdcall(header, 3) -> index or -1; records into it from then on
constexpr uint32_t kReplayAddInput = 0x097E80;  // stdcall(player, input, 1) -> bool. 1: leaves the header alone
constexpr uint32_t kReplayFinishRound = 0x098020;  // cdecl(): the one that is being recorded
constexpr uint32_t kReplaySetUp = 0x0980E0;   // stdcall(index) -> bool: the next fight begins like this round
constexpr uint32_t kReplayStopReading = 0x098930;  // cdecl()
constexpr uint32_t kReplayIsReading = 0x098530;  // cdecl() -> bool
constexpr uint32_t kStreamRoundStart = 0x1A7090;  // thiscall(recorder, index) -> bool: a round for the spectators
constexpr uint32_t kStreamRoundEnd = 0x1A70E0;   // thiscall(recorder)
constexpr uint32_t kRoundInputs = 0x18, kRoundHeader = 0x54;  // in a round: first block of inputs per player
constexpr uint32_t kInputBlockData = 0x10, kInputBlockCount = 0x14;  // a block starts with the next one, or 1
constexpr uint32_t kInputSize = 0x14;        // held, pressed, released, repeated, and a byte: 1 = same tick goes on
constexpr uint32_t kRoundRead = 0x38, kRoundRecorded = 0x40;  // in a round, per player: how many
constexpr uint32_t kRoundFlags = 0x50, kRoundBeingRead = 2;
// GameApp: the running fight, and whether menus are open over it.
constexpr uint32_t kGameAppPtr = 0x5F0860;
constexpr uint32_t kAppMenusOpen = 0x9E0, kAppBattle = 0x9E4;
constexpr uint32_t kAppScreen = 0x794;       // the numbers are in cheat-table/build_table.py, GAME_MODES
constexpr uint32_t kGoToScreen = 0x097580;   // thiscall(GameApp, screen, 0)
constexpr uint32_t kMainMenu = 11, kSelectCharacter = 25, kLoadingScreen = 26, kNoScreen = 56;
// The game's window has a frame and, inside it, a second window that it draws in. The objects of both have the HWND.
constexpr uint32_t kOuterWindowPtr = 0x5F38C0, kInnerWindowPtr = 0x5F38C4, kWindowHandle = 0x04;
constexpr uint32_t kAppDisplay = 0x08;         // GameApp: what switches full screen, size and V-Sync
constexpr uint32_t kDisplayFullscreen = 0x25;  // byte: the FullScreen option is on
// The game measures its own frames (0x6B38F0, 0x6B3520).
constexpr uint32_t kAppPacing = 0x20;  // what sets the speed, from the V-Sync option. It applies when its screen is left
constexpr uint32_t kPacingVsync = 1;   // swap interval 1, and no wait of its own
constexpr uint32_t kPacingTimer = 2;   // swap interval 0, and Sleep for the rest of 16.67 ms
constexpr uint32_t kAppTicks = 0x50;   // counts the ticks
constexpr uint32_t kAppDrawTime = 0xAC, kAppUpdateTime = 0xB0;  // floats: us for this frame's drawing and ticks
constexpr uint32_t kBattlePlayerSize = 0x4EA8;   // in the fight object, per player:
constexpr uint32_t kBattlePlayerDevice = 0x994C;  // index into kInputPlayersOffset
constexpr uint32_t kBattlePlayerFighter = 0x9968;  // handle in the object table
constexpr uint32_t kFighterGaugesSize = 10;
constexpr uint32_t kFighterGauges = 0x1BDA;        // health, recoverable, maximum, skill gauge, ...: 16 bits each
constexpr uint32_t kBattlePlayerKeys = 0x9988;    // key table for kReadButtons
constexpr uint32_t kInputPlayersOffset = 0x04;    // input manager: device pointers by that index

// Loading files. The only place that reads one is 0x724620, on a thread of its own.
constexpr uint32_t kIatReadFile = 0x44E1AC;
// HIMEKAKU_RRboxLoader: loads the hitboxes of a fighter. thiscall(loader, error or null) -> whether it is done, also
// after an error. The game goes on either way, and then uses whatever is there.
constexpr uint32_t kBoxLoaderDone = 0x08D220;
constexpr uint32_t kBoxLoaderVtable = 0x53EDB4;
constexpr uint32_t kBoxLoaderFromArchive = 0x0C;  // byte: which of the two reads below it uses
constexpr uint32_t kBoxLoaderName = 0x10;         // std::wstring
constexpr uint32_t kBoxLoaderFileRead = 0x28, kBoxLoaderArchiveRead = 0x2C;  // 0 once it is done
constexpr uint32_t kBoxLoaderData = 0x34, kBoxLoaderError = 0x3C, kBoxLoaderSize = 0x40;
constexpr uint32_t kStringCapacity = 0x14;  // MSVC's std::basic_string

// Fighters and their hitboxes, for training mode.
constexpr uint32_t kObjectHandle = 0x04, kObjectOwner = 0x08;  // projectiles: handle of their fighter
// An object that stands still for a super move: one of its timers is above 0. Bit kNeverStopsBit exempts it.
constexpr std::array<uint32_t, 3> kStopTimers = {0x32, 0x36, 0x3A};  // 16 bits each
constexpr uint32_t kNeverStops = 0x2C, kNeverStopsBit = 0x10;
// Fighters (LCharacter), 16 bits each.
constexpr uint32_t kHitstop = 0x1BD6;       // counts down to 0 and then stays at -1; the object stands still
constexpr uint32_t kFighterAction = 0x1C22;  // docs/training.md
constexpr uint32_t kFighterActionFrame = 0x262E;  // 1 in the first tick of an action; stops in hitstop
constexpr uint32_t kFighterAnimation = 0x2636;
constexpr uint32_t kFighterClock = 0x30;     // goes up by 1 in every tick of a round
constexpr uint32_t kFighterPlayedBy = 0x1C48, kPlayedByComputer = 2;  // 32 bits
constexpr uint32_t kFighterReadInput = 0x1ACA30;  // cdecl(object): reads its buttons, live or recorded, every tick
constexpr uint32_t kBattleKind = 0x18768, kBattleKindVersus = 5, kBattleKindTraining = 7;  // fight object
// Hitboxes: every tick, each object adds its boxes to these lists, kCompareBoxes looks for overlaps, and the lists are
// emptied. An entry starts with the object's handle (0 = taken back), the centre and half the size (x, y, z floats).
constexpr uint32_t kCompareBoxes = 0x234F40;  // cdecl()
constexpr uint32_t kBoxListRoom = 256;
constexpr uint32_t kAttackBoxesPtr = 0x5FB500, kAttackBoxHalf = 0x61611C, kAttackBoxCounts = 0x616104;  // two counts
constexpr uint32_t kGuardBoxes = 0x608D04, kGuardBoxCount = 0x61610C;
constexpr uint32_t kHurtBoxes = 0x60F904, kHurtBoxCount = 0x616110;
constexpr uint32_t kPushBoxes = 0x611D04, kPushBoxCount = 0x616114;
constexpr uint32_t kThrowableBoxes = 0x613D04, kThrowableBoxCount = 0x616118;
constexpr uint32_t kAttackBoxSize = 0x6C, kHurtBoxSize = 0x24, kPushBoxSize = 0x20;  // kGuardBoxes: like attacks
constexpr uint8_t kAttackKindThrow = 2, kAttackKindOtherThrow = 0x0A;  // byte +0x1C of an attack
constexpr uint32_t kFightCameraPtr = 0x5F8160;  // RCameraNode of the scene with the fighters
constexpr uint32_t kCameraMatrix = 0x1F0;       // projection * view: 4 rows of 4 floats

}  // namespace bsr::addr

#include "playback.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <cstddef>
#include <optional>
#include <span>
#include <utility>

#include "addresses.h"
#include "hook.h"
#include "log.h"
#include "pointer.h"
#include "replay_file.h"
#include "replay_folder.h"
#include "replay_game.h"

namespace bsr {
namespace {

constexpr uint32_t kSecond = 60;  // ticks
constexpr uint32_t kJump = 5 * kSecond;

const BsimCore* g_core = nullptr;

struct Speed {
    const char* name;
    int ticks;   // per frame
    int frames;  // per tick, or for `ticks`
};
constexpr auto kSpeeds = std::to_array<Speed>({
    {.name = "1/4x", .ticks = 1, .frames = 4},
    {.name = "1/2x", .ticks = 1, .frames = 2},
    {.name = "1x", .ticks = 1, .frames = 1},
    {.name = "2x", .ticks = 2, .frames = 1},
    {.name = "4x", .ticks = 4, .frames = 1},
});
constexpr size_t kNormalSpeed = 2;

// A save in one of our slots.
struct Save {
    bool used = false;
    uint32_t time = 0;
};
constexpr size_t kSaves = 7;           // for going back: the first one is the start of the round
constexpr size_t kTakeoverSlot = kSaves;
constexpr uint32_t kTicksPerSave = 5 * kSecond;

struct Playback {
    Phase phase = Phase::kNone;
    Replay replay;
    std::optional<size_t> next_round;   // where to go on after kLeaving
    size_t round = 0;
    uint32_t waited = 0;                // for the fight to begin
    size_t speed = kNormalSpeed;
    int frame = 0;                      // for speeds below 1
    std::optional<uint32_t> skip_to;    // time in this round
    std::optional<size_t> skip_round;   // until this round is over
    std::array<Save, kSaves + 1> saves = {};
    size_t fighter = 0;
    int countdown = 0;
    bool tick_first = false;            // before the countdown: one tick of the recording
    bool different = false;
};
Playback g_playback;
std::wstring g_wanted;  // the file to play next
std::string g_message;
int g_message_frames = 0;

void Say(std::string text) {
    constexpr int kFrames = 150;
    g_message = std::move(text);
    g_message_frames = kFrames;
}

auto GameApp() -> uintptr_t { return *AsPointer<const uint32_t*>(Rva(addr::kGameAppPtr)); }
auto Screen() -> uint32_t { return *AsPointer<const uint32_t*>(GameApp() + addr::kAppScreen); }
void GoToScreen(uint32_t screen) {
    AsPointer<void(__fastcall*)(uintptr_t, int, uint32_t, uint32_t)>(Rva(addr::kGoToScreen))(GameApp(), 0, screen, 0);
}

auto InFight() -> bool { return CurrentBattleState() == addr::kBattleFight && RoundBeingRead().has_value(); }
// Inputs read so far in this round, which is the same as ticks.
auto Now() -> uint32_t {
    const auto round = RoundBeingRead();
    return round ? InputsRead(*round) : 0;
}

// Goes up in every tick of a round, or 0.
auto FightClock() -> uint16_t {
    const uintptr_t fighter = ReplayFighterObjects()[0];
    return fighter != 0 ? *AsPointer<const uint16_t*>(fighter + addr::kFighterClock) : uint16_t{0};
}

// ---- Taking over: one fighter reads the player's own buttons, as if there was no recording

using ReadInputFn = void(__cdecl*)(uintptr_t object);
using IsReadingFn = bool(__cdecl*)();
using PlayerDeviceFn = uintptr_t(__fastcall*)(int32_t player);
ReadInputFn g_read_input = nullptr;
IsReadingFn g_is_reading = nullptr;
PlayerDeviceFn g_player_device = nullptr;
bool g_live = false;        // while the fighter that the player has taken over reads its buttons
uintptr_t g_device = 0;     // the keyboard or controller that was used last

// Any of them can play either side, because most players have only one connected.
void FindDevice() {
    constexpr size_t kDeviceSlots = 8;
    const auto manager = *AsPointer<const uint32_t*>(Rva(addr::kInputManagerPtr));
    if (manager == 0) { return; }
    bool still_there = false;
    for (size_t slot = 0; slot < kDeviceSlots; ++slot) {
        const uintptr_t device = *AsPointer<const uint32_t*>(manager + addr::kInputDevicesOffset + (slot * sizeof(uint32_t)));
        if (device == 0) { continue; }
        if (*AsPointer<const uint32_t*>(device + addr::kDevicePressed) != 0) { g_device = device; }
        still_there = still_there || device == g_device;
    }
    if (!still_there) { g_device = 0; }
}

void __cdecl ReadInputHook(uintptr_t object) {
    g_live = g_playback.phase == Phase::kTaken && object != 0 && object == ReplayFighterObjects()[g_playback.fighter];
    g_read_input(object);
    g_live = false;
}
auto __cdecl IsReadingHook() -> bool { return !g_live && g_is_reading(); }
auto __fastcall PlayerDeviceHook(int32_t player) -> uintptr_t {
    return g_live && g_device != 0 ? g_device : g_player_device(player);
}

// ---- Saves

auto WhyNot(BsimSaveResult result) -> const char* {
    switch (result) {
        case BsimSaveResult::kNoRollback: return "Needs the rollback extension";
        case BsimSaveResult::kNoRoom: return "No memory left for this";
        default: return "Not now";
    }
}

auto HasSlots() -> bool { return g_core->size > offsetof(BsimCore, load_slot) && g_core->slot_count > kTakeoverSlot; }

auto SaveIn(size_t slot) -> BsimSaveResult {
    if (!HasSlots()) { return BsimSaveResult::kNoRollback; }
    const BsimSaveResult result = g_core->save_slot(static_cast<uint32_t>(slot));
    if (result == BsimSaveResult::kDone) { g_playback.saves[slot] = {.used = true, .time = Now()}; }
    return result;
}

auto LoadFrom(size_t slot) -> bool {
    if (!g_playback.saves[slot].used) { return false; }
    if (g_core->load_slot(static_cast<uint32_t>(slot)) != BsimSaveResult::kDone) {
        g_playback.saves[slot].used = false;  // another extension went back to before it
        return false;
    }
    const uint32_t time = g_playback.saves[slot].time;
    // Going back drops all later saves.
    for (Save& save : g_playback.saves) { save.used = save.used && save.time <= time; }
    return true;
}

// For going back later. At most one per frame.
void KeepSaving() {
    if (!InFight() || !HasSlots()) { return; }
    const std::span<Save> saves = std::span(g_playback.saves).first(kSaves);
    const uint32_t now = Now();
    if (!saves[0].used) {
        // Without the start of the round, for example because there is no rollback, the others are of no use either.
        SaveIn(0);
        return;
    }
    uint32_t newest = 0;
    for (const Save& save : saves) { newest = std::max(newest, save.used ? save.time : 0); }
    if (now < newest + kTicksPerSave) { return; }
    const auto later = saves.subspan(1);
    auto place = std::ranges::find(later, false, &Save::used);
    const auto oldest = std::ranges::min_element(later, {}, &Save::time);
    if (place == later.end()) { place = oldest; }
    const auto slot = [&](std::span<Save>::iterator save) -> size_t { return static_cast<size_t>(save - later.begin()) + 1; };
    if (SaveIn(slot(place)) != BsimSaveResult::kNoRoom || place == oldest) { return; }
    // No memory for one more, so take the oldest of those that we have.
    const auto used = [](const Save& save) -> uint32_t { return save.used ? save.time : UINT32_MAX; };
    const auto oldest_used = std::ranges::min_element(later, {}, used);
    if (oldest_used->used) { SaveIn(slot(oldest_used)); }
}

// ---- Beginning and ending

void ForgetRound() {
    g_playback.saves = {};
    g_playback.skip_to.reset();
}

void EndPlayback() {
    if (g_playback.phase == Phase::kNone) { return; }
    if (CurrentReplayMode() == ReplayMode::kPlaying) {
        AsPointer<void(__cdecl*)()>(Rva(addr::kReplayStopReading))();
        SetReplayMode(ReplayMode::kNone, addr::kNoScreen);
    }
    ClearReplayRounds();
    g_playback = {};
    g_message_frames = 0;
}

// Gives the game all rounds afresh. It would go on with a round where it stopped reading it the last time.
auto GiveRounds() -> bool {
    AsPointer<void(__cdecl*)()>(Rva(addr::kReplayStopReading))();
    ClearReplayRounds();
    return std::ranges::all_of(g_playback.replay.rounds, &GiveRound);
}

void BeginRound(size_t round) {
    ForgetRound();
    g_playback.phase = Phase::kLoading;
    g_playback.round = round;
    g_playback.next_round.reset();
    g_playback.skip_round.reset();
    g_playback.waited = 0;
    const auto set_up = AsPointer<bool(__stdcall*)(uint32_t)>(Rva(addr::kReplaySetUp));
    if (!GiveRounds() || !set_up(static_cast<uint32_t>(round))) {
        Log("viewer: the game didn't take round %u", static_cast<unsigned>(round + 1));
        EndPlayback();
        Say("This replay doesn't work");
        return;
    }
    SetReplayMode(ReplayMode::kPlaying, addr::kMainMenu);
    GoToScreen(addr::kLoadingScreen);
}

void Leave(std::optional<size_t> next_round) {
    g_playback.phase = Phase::kLeaving;
    g_playback.next_round = next_round;
    GoToScreen(addr::kMainMenu);
}

// Starts the file that the player picked, if the game is in a menu from where that works.
void PlayWanted() {
    const std::wstring path = std::exchange(g_wanted, {});
    if (CurrentBattleMode() != 0 || (Screen() != addr::kMainMenu && Screen() != addr::kSelectCharacter)) {
        Say("Go to the main menu to play a replay");
        return;
    }
    std::optional<Replay> replay = LoadReplay(path);
    if (!replay) {
        Log("viewer: the file isn't a replay, or it is damaged");
        Say("This file doesn't work");
        return;
    }
    // Played as a match on this PC, because there is nobody at the other end of an online one.
    for (ReplayRound& round : replay->rounds) { round.header[0] = static_cast<uint8_t>(addr::kBattleKindVersus); }
    Log("viewer: playing %s, %u rounds, recorded with BSIM %s", DescribeReplay(*replay).c_str(), static_cast<unsigned>(replay->rounds.size()),
        replay->version.c_str());
    g_playback = {};
    g_playback.replay = std::move(*replay);
    BeginRound(0);
}

// ---- Ticks

void Compare(uint32_t before) {
    if (g_playback.phase != Phase::kWatching || g_playback.different) { return; }
    const uint32_t now = Now();
    if (now == before) { return; }
    const std::vector<ReplayCheck>& checks = g_playback.replay.rounds[g_playback.round].checks;
    const auto check = std::ranges::lower_bound(checks, now, {}, &ReplayCheck::input);
    if (check == checks.end() || check->input != now || check->hash == HashFight()) { return; }
    g_playback.different = true;
    Log("viewer: round %u plays out differently, noticed after %u inputs", static_cast<unsigned>(g_playback.round + 1), static_cast<unsigned>(now));
}

void RunTick(void(__cdecl* run_tick)()) {
    const uint32_t before = Now();
    run_tick();
    if (CurrentBattleMode() == 0) { return; }
    const auto reading = RoundBeingRead();
    if (reading && *reading != g_playback.round && *reading < g_playback.replay.rounds.size()) {
        g_playback.round = *reading;
        ForgetRound();
    }
    if (reading && CurrentBattleState() == addr::kBattleWaiting) {
        WriteUnsetMemory(g_playback.replay.rounds[g_playback.round].unset);
    }
    Compare(before);
}

auto Skipping() -> bool {
    if (g_playback.skip_round && (g_playback.round != *g_playback.skip_round && InFight())) { g_playback.skip_round.reset(); }
    if (g_playback.skip_to && (Now() >= *g_playback.skip_to || !InFight())) { g_playback.skip_to.reset(); }
    return g_playback.skip_to || g_playback.skip_round;
}

// While the game takes down a round and loads the next one. It only frees the old textures after a few drawn frames, so
// with many ticks per frame there would be two sets of them. Those don't always fit, and then the game waits forever.
auto ChangingRound() -> bool {
    const uint32_t state = CurrentBattleState();
    return state > addr::kBattleRoundOver || state < addr::kBattleIntro;
}

// As many ticks as fit in a frame.
void SkipAhead(void(__cdecl* run_tick)()) {
    constexpr int64_t kMilliseconds = 11;
    constexpr int64_t kPerSecond = 1000;
    LARGE_INTEGER frequency = {};
    LARGE_INTEGER start = {};
    LARGE_INTEGER now = {};
    QueryPerformanceFrequency(&frequency);
    QueryPerformanceCounter(&start);
    do {
        RunTick(run_tick);
        QueryPerformanceCounter(&now);
    } while (CurrentBattleMode() != 0 && !ChangingRound() && Skipping() &&
             (now.QuadPart - start.QuadPart) * kPerSecond < kMilliseconds * frequency.QuadPart);
}

void Watch(void(__cdecl* run_tick)()) {
    KeepSaving();
    if (Skipping()) {
        SkipAhead(run_tick);
        return;
    }
    const Speed& speed = kSpeeds[g_playback.speed];
    if (++g_playback.frame < speed.frames) { return; }
    g_playback.frame = 0;
    for (int i = 0; i < speed.ticks && CurrentBattleMode() != 0; ++i) {
        const uint16_t clock = FightClock();
        RunTick(run_tick);
        // An extension that has paused the fight holds back the first tick of each frame, but not the others.
        if (ChangingRound() || (InFight() && FightClock() == clock)) { return; }
    }
}

// A load alone leaves things behind that only change in a tick: the hitboxes on the screen, and the sounds that began after
// the save. So every way back also runs at least one tick, even if the fight stands still then.
void SkipAtLeastOneTick(uint32_t time) {
    if (InFight()) { g_playback.skip_to = std::max(time, Now() + 1); }
}

void BackToReplay() {
    if (!LoadFrom(kTakeoverSlot)) {
        Say("Can't go back from here");
        return;
    }
    g_playback.phase = Phase::kWatching;
    SkipAtLeastOneTick(Now());
}

void CountDown(void(__cdecl* run_tick)()) {
    FindDevice();
    if (std::exchange(g_playback.tick_first, false)) {
        // An extension that has paused the fight holds back the first tick of each frame, but not the others.
        constexpr int kMostTries = 2;
        const uint32_t before = Now();
        for (int i = 0; i < kMostTries && InFight() && Now() == before; ++i) { RunTick(run_tick); }
    }
    if (--g_playback.countdown <= 0) { g_playback.phase = Phase::kTaken; }
}

void PlayTaken(void(__cdecl* run_tick)()) {
    // Before the tick, because a load isn't allowed after it.
    if (CurrentBattleState() != addr::kBattleFight) {
        BackToReplay();
        const bool back = g_playback.phase == Phase::kWatching;
        g_playback.phase = Phase::kWatching;  // or it goes on with what comes after the round
        if (back) { Say("The round was over. Back in the replay"); }
    }
    FindDevice();
    RunTick(run_tick);
}

// ---- Commands

void Count() {
    constexpr int kCountdown = 3 * static_cast<int>(kSecond);
    g_playback.phase = Phase::kCountdown;
    g_playback.countdown = kCountdown;
    g_playback.tick_first = true;  // the first time too, so that every try begins at the same moment
    g_playback.skip_to.reset();
}

void TakeOver(size_t fighter) {
    if (g_playback.phase == Phase::kCountdown || g_playback.phase == Phase::kTaken) {
        // The other side, from the same moment.
        if (!LoadFrom(kTakeoverSlot)) { return; }
    } else if (!InFight() || Skipping()) {
        Say("Only during a round");
        return;
    }
    const uintptr_t object = ReplayFighterObjects()[fighter];
    if (object == 0 || *AsPointer<const uint32_t*>(object + addr::kFighterPlayedBy) == addr::kPlayedByComputer) {
        Say("The computer plays this fighter");
        return;
    }
    if (g_playback.phase == Phase::kWatching) {
        if (const BsimSaveResult result = SaveIn(kTakeoverSlot); result != BsimSaveResult::kDone) {
            Say(WhyNot(result));
            return;
        }
    }
    g_playback.fighter = fighter;
    Count();
}

void TakeOverAgain() {
    if (g_playback.saves[kTakeoverSlot].used && LoadFrom(kTakeoverSlot)) {
        Count();
    } else {
        Say("Take over with 1 or 2 first");
    }
}

// To a moment of this round, from the last save before it.
void GoBackTo(uint32_t time) {
    const std::span<Save> saves = std::span(g_playback.saves).first(kSaves);
    for (;;) {
        const auto usable = [&](const Save& save) -> int64_t { return save.used && save.time <= time ? int64_t{save.time} : -1; };
        const auto best = std::ranges::max_element(saves, {}, usable);
        if (usable(*best) < 0) { break; }
        if (!LoadFrom(static_cast<size_t>(best - saves.begin()))) { continue; }  // it isn't used any more now
        SkipAtLeastOneTick(time);
        return;
    }
    Say(HasSlots() ? "Can't go back from here" : WhyNot(BsimSaveResult::kNoRollback));
}

// In the round, at the start of it, or at the end of the last skip if that still goes on.
auto Target() -> uint32_t { return g_playback.skip_to.value_or(Now()); }

void GoBack(uint32_t ticks) {
    if (!InFight()) { return; }
    const Save& start = g_playback.saves[0];
    const uint32_t target = Target();
    const uint32_t earliest = start.used ? start.time : 0;
    GoBackTo(target > earliest + ticks ? target - ticks : earliest);
}

void PreviousRound() {
    constexpr uint32_t kJustBegun = 2 * kSecond;
    if (InFight() && Now() > kJustBegun && g_playback.saves[0].used) {
        GoBackTo(g_playback.saves[0].time);
    } else if (g_playback.round > 0) {
        Leave(g_playback.round - 1);
    } else {
        Say("This is the first round");
    }
}

void NextRound() {
    if (g_playback.round + 1 < g_playback.replay.rounds.size()) {
        g_playback.skip_to.reset();
        g_playback.skip_round = g_playback.round;
    } else {
        Say("This is the last round");
    }
}

void ChangeSpeed(bool faster) {
    if (faster && g_playback.speed + 1 < kSpeeds.size()) { ++g_playback.speed; }
    if (!faster && g_playback.speed > 0) { --g_playback.speed; }
    g_playback.frame = 0;
}

void DoWhileWatching(Command command) {
    switch (command) {
        case Command::kSlower: ChangeSpeed(false); break;
        case Command::kFaster: ChangeSpeed(true); break;
        case Command::kBack: GoBack(kJump); break;
        case Command::kForward:
            if (InFight()) { g_playback.skip_to = Target() + kJump; }
            break;
        case Command::kPreviousRound: PreviousRound(); break;
        case Command::kNextRound: NextRound(); break;
        default: break;
    }
}

auto Hooks() -> bool {
    return HookGame(addr::kFighterReadInput, &ReadInputHook, &g_read_input, "buttons of a fighter") &&
           HookGame(addr::kReplayIsReading, &IsReadingHook, &g_is_reading, "whether a replay is read") &&
           HookGame(addr::kPlayerDevice, &PlayerDeviceHook, &g_player_device, "device of a player");
}

}  // namespace

auto PlaybackStart(const BsimCore* core) -> bool {
    g_core = core;
    return Hooks();
}

auto PlaybackStop() -> bool {
    if (g_playback.phase != Phase::kNone && CurrentBattleMode() != 0) { GoToScreen(addr::kMainMenu); }
    EndPlayback();
    g_wanted.clear();
    const bool input = g_core->unhook(addr::kFighterReadInput, reinterpret_cast<void*>(&ReadInputHook)) != 0;
    const bool reading = g_core->unhook(addr::kReplayIsReading, reinterpret_cast<void*>(&IsReadingHook)) != 0;
    const bool device = g_core->unhook(addr::kPlayerDevice, reinterpret_cast<void*>(&PlayerDeviceHook)) != 0;
    return input && reading && device;
}

void PlayReplay(const std::wstring& path) { g_wanted = path; }

void Do(Command command) {
    if (g_playback.phase == Phase::kNone || g_playback.phase == Phase::kLeaving || CurrentBattleMode() == 0) { return; }
    if (command == Command::kStop) {
        Leave(std::nullopt);
    } else if (command == Command::kTakeFirst || command == Command::kTakeSecond) {
        TakeOver(command == Command::kTakeFirst ? 0 : 1);
    } else if (command == Command::kAgain) {
        TakeOverAgain();
    } else if (g_playback.phase == Phase::kWatching) {
        DoWhileWatching(command);
    } else if (command == Command::kBackToReplay) {
        BackToReplay();
    }
}

void PlaybackTick(void(__cdecl* run_tick)()) {
    if (g_message_frames > 0) { --g_message_frames; }
    if (!g_wanted.empty()) {
        if (g_playback.phase == Phase::kNone) {
            PlayWanted();
        } else if (g_playback.phase != Phase::kLeaving && CurrentBattleMode() != 0) {
            Leave(std::nullopt);  // and then plays the other one
        }
    }
    switch (g_playback.phase) {
        case Phase::kNone: run_tick(); return;
        case Phase::kLoading: {
            constexpr uint32_t kLongest = 60 * kSecond;
            RunTick(run_tick);
            if (CurrentBattleMode() != 0) {
                g_playback.phase = Phase::kWatching;
            } else if (++g_playback.waited > kLongest) {
                Log("viewer: the fight didn't begin");
                EndPlayback();
            }
            return;
        }
        case Phase::kLeaving:
            run_tick();
            if (CurrentBattleMode() != 0 || Screen() != addr::kMainMenu) { return; }
            if (g_playback.next_round) {
                BeginRound(*g_playback.next_round);
            } else {
                EndPlayback();
            }
            return;
        case Phase::kWatching: Watch(run_tick); break;
        case Phase::kCountdown:
            CountDown(run_tick);
            break;
        case Phase::kTaken: PlayTaken(run_tick); break;
    }
    if (CurrentBattleMode() == 0) { EndPlayback(); }  // the game goes to the main menu by itself
}

auto Status() -> PlaybackStatus {
    PlaybackStatus status;
    status.phase = g_playback.phase;
    status.message = g_message_frames > 0 ? g_message : std::string();
    if (g_playback.phase == Phase::kNone) { return status; }
    status.round = g_playback.round;
    status.rounds = g_playback.replay.rounds.size();
    status.time = Now();
    status.length = g_playback.round < status.rounds ? g_playback.replay.rounds[g_playback.round].Length() : 0;
    status.speed = Skipping() ? "skipping" : kSpeeds[g_playback.speed].name;
    status.fighter = g_playback.fighter;
    status.countdown = g_playback.countdown;
    status.different = g_playback.different;
    return status;
}

}  // namespace bsr

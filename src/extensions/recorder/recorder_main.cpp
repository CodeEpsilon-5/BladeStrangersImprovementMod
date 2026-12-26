// bsim_recorder.dll: writes every match to a file, as an extension of winmm.dll. It switches on the recorder that the
// game has for spectators, and copies what that has recorded. The viewer (bsim_viewer.dll) plays the files.
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "addresses.h"
#include "bsim_extension.h"
#include "hook.h"
#include "log.h"
#include "match_session.h"
#include "pointer.h"
#include "recorder_version.h"
#include "replay_file.h"
#include "replay_folder.h"
#include "replay_game.h"

namespace bsr {
namespace {

const BsimCore* g_core = nullptr;
bool g_record_local = true;
bool g_record_online = false;

// A match, from the first tick of its battle until the battle is gone.
struct Match {
    uintptr_t battle = 0;    // 0: there is none
    bool wanted = false;     // we write it to a file
    bool switched_on = false;  // by us, so we also switch the game's recorder off
    bool online = false;
    std::vector<ReplayRound> rounds;  // the finished ones, copied
    // Of the round that goes on.
    std::optional<UnsetMemory> unset;
    std::vector<ReplayCheck> checks;
    int looks_left = 0;  // at the last round, whether it has changed
    int until_next_look = 0;
};
Match g_match;

// ---- Files

void WriteMatch() {
    std::vector<ReplayRound> rounds = std::exchange(g_match.rounds, {});
    if (rounds.empty()) { return; }
    for (size_t i = 0; i < rounds.size(); ++i) {
        Log("recorder: round %u: %u and %u inputs, hash %08X", static_cast<unsigned>(i + 1), static_cast<unsigned>(rounds[i].inputs[0].size()),
            static_cast<unsigned>(rounds[i].inputs[1].size()), static_cast<unsigned>(HashInputs(rounds[i])));
    }
    const Replay replay = {.version = g_core->loader_version, .online = g_match.online, .rounds = std::move(rounds)};
    if (!UnpackReplay(PackReplay(replay))) { Log("recorder: the viewer won't take this match, because it is too long or has unknown settings"); }
    const std::optional<std::string> name = SaveReplay(ReplayFolder(g_core->ini_path), replay);
    Log("recorder: %s", name ? ("saved " + *name).c_str() : "the file couldn't be written");
}

// ---- The rounds of a match

// How often we look at a finished round again. Online, a rollback can still change its last inputs.
constexpr int kLooks = 4, kTicksBetweenLooks = 30;

void CopyFinishedRound(size_t index) {
    ReplayRound round = CopyRound(index);
    if (index < g_match.rounds.size()) {  // another look
        ReplayRound& copy = g_match.rounds[index];
        if (copy.inputs != round.inputs) { copy.inputs = std::move(round.inputs); }
        return;
    }
    round.unset = g_match.unset.value_or(UnsetMemory{});
    round.checks = std::exchange(g_match.checks, {});
    g_match.unset.reset();
    g_match.rounds.push_back(std::move(round));
    g_match.looks_left = kLooks;
    g_match.until_next_look = kTicksBetweenLooks;
}

void FollowRecording(size_t index) {
    // A rollback went back to before the end of the round.
    if (index < g_match.rounds.size()) { g_match.rounds.resize(index); }
    while (g_match.rounds.size() < index) { CopyFinishedRound(g_match.rounds.size()); }
    if (CurrentBattleState() == addr::kBattleWaiting) { g_match.unset = ReadUnsetMemory(); }
    // Online, a tick can still be a guess that a rollback corrects later. So the check would be wrong.
    if (g_match.online) { return; }
    const uint32_t inputs = RecordedInputs(index);
    // The training tools can go back to an earlier moment.
    while (!g_match.checks.empty() && g_match.checks.back().input > inputs) { g_match.checks.pop_back(); }
    constexpr uint32_t kInputsPerCheck = 60;
    if (inputs == 0 || inputs % kInputsPerCheck != 0) { return; }
    if (!g_match.checks.empty() && g_match.checks.back().input == inputs) { return; }
    g_match.checks.push_back({.input = inputs, .hash = HashFight()});
}

void FollowRounds() {
    const size_t count = ReplayRoundCount();
    // A rematch drops the recorded rounds, and goes on in the same battle.
    if (count < g_match.rounds.size()) { WriteMatch(); }
    if (const auto recording = RoundBeingRecorded(); recording) {
        FollowRecording(*recording);
        return;
    }
    while (g_match.rounds.size() < count) { CopyFinishedRound(g_match.rounds.size()); }
    if (count == 0 || g_match.looks_left == 0 || --g_match.until_next_look > 0) { return; }
    g_match.until_next_look = kTicksBetweenLooks;
    --g_match.looks_left;
    CopyFinishedRound(count - 1);
}

// ---- Matches

auto KindOfFight() -> uint32_t {
    const auto app = *AsPointer<const uint32_t*>(Rva(addr::kGameAppPtr));
    const auto battle = *AsPointer<const uint32_t*>(app + addr::kAppBattle);
    return battle != 0 ? *AsPointer<const uint32_t*>(battle + addr::kBattleKind) : 0;
}

void BeginMatch(uintptr_t battle) {
    g_match = {};
    g_match.battle = battle;
    const ReplayMode mode = CurrentReplayMode();
    const auto session = CurrentMatchSession();
    g_match.online = OnlineSession();
    if (g_match.online) {
        // Spectators have no side, and their game is already playing a recording back.
        if (!g_record_online || !session || session->local_player < 0 || mode == ReplayMode::kPlaying) { return; }
    } else if (!g_record_local || KindOfFight() != addr::kBattleKindVersus || mode != ReplayMode::kNone) {
        return;
    }
    g_match.wanted = true;
    // Online, the game itself records on one of the two PCs, for spectators.
    if (mode == ReplayMode::kRecording) { return; }
    ClearReplayRounds();
    SetReplayMode(ReplayMode::kRecording, addr::kNoScreen);
    g_match.switched_on = true;
}

void EndMatch() {
    if (g_match.wanted) { WriteMatch(); }
    if (g_match.switched_on && CurrentReplayMode() != ReplayMode::kPlaying) {
        AsPointer<void(__cdecl*)()>(Rva(addr::kReplayFinishRound))();
        if (CurrentReplayMode() == ReplayMode::kRecording) { SetReplayMode(ReplayMode::kNone, addr::kNoScreen); }
        ClearReplayRounds();
    }
    g_match = {};
}

void __cdecl AroundTick(uintptr_t /*app*/, void(__cdecl* run_tick)()) {
    run_tick();
    const uintptr_t battle = CurrentBattleMode();
    if (battle != g_match.battle) {
        EndMatch();
        if (battle != 0) { BeginMatch(battle); }
    }
    if (g_match.wanted) { FollowRounds(); }
}

// ---- The stream to spectators. The game starts it for every round that it records, but only the PC that the
// spectators are connected to should send it. So it stays off where only we wanted the recording.

using StreamRoundStartFn = bool(__fastcall*)(uintptr_t recorder, int edx, int32_t round);
using StreamRoundEndFn = void(__fastcall*)(uintptr_t recorder, int edx);
StreamRoundStartFn g_stream_round_start = nullptr;
StreamRoundEndFn g_stream_round_end = nullptr;

auto __fastcall StreamRoundStartHook(uintptr_t recorder, int edx, int32_t round) -> bool {
    return g_match.switched_on || g_stream_round_start(recorder, edx, round);
}
void __fastcall StreamRoundEndHook(uintptr_t recorder, int edx) {
    if (!g_match.switched_on) { g_stream_round_end(recorder, edx); }
}

auto Start() -> bool {
    return HookGame(addr::kStreamRoundStart, &StreamRoundStartHook, &g_stream_round_start, "stream of a round") &&
           HookGame(addr::kStreamRoundEnd, &StreamRoundEndHook, &g_stream_round_end, "end of a stream");
}

auto Stop() -> bool {
    EndMatch();
    const bool start_unhooked = g_core->unhook(addr::kStreamRoundStart, reinterpret_cast<void*>(&StreamRoundStartHook)) != 0;
    return g_core->unhook(addr::kStreamRoundEnd, reinterpret_cast<void*>(&StreamRoundEndHook)) != 0 && start_unhooked;
}

constexpr auto kSettings = std::to_array<BsimSetting>({
    {
        .key = "local",
        .label = "Record versus matches on this PC",
        .note = "Every finished round, in bsim\\replays.",
        .format = nullptr,
        .lowest = 0,
        .highest = 1,
        .standard = 1,
        .set = [](int32_t value) -> void { g_record_local = value != 0; },
    },
    {
        .key = "online",
        .label = "Record online matches (experimental)",
        .note = "From the next match on. Not tested with spectators yet.",
        .format = nullptr,
        .lowest = 0,
        .highest = 1,
        .standard = 0,
        .set = [](int32_t value) -> void { g_record_online = value != 0; },
    },
});

BsimExtension g_extension = {};

}  // namespace

void LogLine(const char* text) { g_core->log(text); }
auto HookAddress(uint32_t rva, void* detour, void** original, const char* what) -> bool {
    return g_core->hook(rva, detour, original, what) != 0;
}

}  // namespace bsr

extern "C" __declspec(dllexport) constexpr BsimDeclaration BsimExtensionDeclaration = {
    .size = sizeof(BsimDeclaration),
    .interface_version = kBsimInterface,
    .network_version = 0,
    .gameplay = BsimGameplay::kUnchanged,
    .switching = BsimSwitching::kAnytime,
    .id = BsimText<kBsimIdSize>("recorder"),
    .version = BsimText<kBsimVersionSize>(bsr::kRecorderVersion),
};

extern "C" __declspec(dllexport) auto __cdecl BsimLoad(const BsimCore* core) -> const BsimExtension* {
    bsr::g_core = core;
    BsimExtension& extension = bsr::g_extension;
    extension.size = sizeof(extension);
    extension.working = 1;
    extension.set_active = [](int32_t active) -> int32_t {
        const bool success = active != 0 ? bsr::Start() : bsr::Stop();
        return success ? 1 : 0;
    };
    extension.tab = "Recorder";
    extension.settings = bsr::kSettings.data();
    extension.setting_count = bsr::kSettings.size();
    extension.around_tick = &bsr::AroundTick;
    return &extension;
}

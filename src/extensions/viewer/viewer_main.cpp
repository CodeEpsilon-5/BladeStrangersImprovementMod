// bsim_viewer.dll: plays the replays that bsim_recorder.dll has written, as an extension of winmm.dll. Offline only.
#include <windows.h>

#include <array>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "addresses.h"
#include "bsim_extension.h"
#include "canvas.h"
#include "hook.h"
#include "iat.h"
#include "key.h"
#include "log.h"
#include "playback.h"
#include "pointer.h"
#include "replay_folder.h"
#include "replay_game.h"
#include "viewer_version.h"

namespace bsr {
namespace {

const BsimCore* g_core = nullptr;
bool g_show_status = true;

// ---- The list of files

std::wstring g_folder;
std::vector<ReplayEntry> g_entries;
uint64_t g_folder_changed = 0;
int g_until_next_look = 0;
int32_t g_chosen = -1;

// Not during a fight, because Windows can take a moment to answer.
void FollowFolder() {
    constexpr int kTicksBetweenLooks = 60;
    if (CurrentBattleMode() != 0 || --g_until_next_look > 0) { return; }
    g_until_next_look = kTicksBetweenLooks;
    const uint64_t changed = FolderChanged(g_folder);
    if (changed == g_folder_changed) { return; }
    g_folder_changed = changed;
    g_entries = ListReplays(g_folder);
    g_chosen = -1;
}

// ---- Keys

struct CommandKey {
    Key key;
    Command command;
};

void ReadKeys() {
    static Key play(VK_F2);
    static auto keys = std::to_array<CommandKey>({
        {.key = Key('1'), .command = Command::kTakeFirst},
        {.key = Key('2'), .command = Command::kTakeSecond},
        {.key = Key('3'), .command = Command::kBackToReplay},
        {.key = Key('4'), .command = Command::kAgain},
        {.key = Key('5'), .command = Command::kSlower},
        {.key = Key('6'), .command = Command::kFaster},
        {.key = Key('7'), .command = Command::kBack},
        {.key = Key('8'), .command = Command::kForward},
        {.key = Key('9'), .command = Command::kPreviousRound},
        {.key = Key('0'), .command = Command::kNextRound},
    });
    const bool in_front = GameIsInFront();
    if (play.Pressed(in_front)) {
        if (Status().phase != Phase::kNone) {
            Do(Command::kStop);
        } else if (!g_entries.empty() && CurrentBattleMode() == 0) {
            PlayReplay(g_entries.front().path);
        }
    }
    for (CommandKey& entry : keys) {
        if (entry.key.Pressed(in_front)) { Do(entry.command); }
    }
}

void __cdecl AroundTick(uintptr_t /*app*/, void(__cdecl* run_tick)()) {
    FollowFolder();
    ReadKeys();
    PlaybackTick(run_tick);
}

// ---- What is on the screen

constexpr Color kWhite = {.red = 255, .green = 255, .blue = 255, .alpha = 255};
constexpr Color kOrange = {.red = 255, .green = 160, .blue = 30, .alpha = 255};
constexpr Color kPanel = {.red = 0, .green = 0, .blue = 0, .alpha = 170};

// In the middle of the screen, from left to right.
void WriteLine(float top, float size, Color color, const std::string& text) {
    constexpr float kMargin = 6;
    const float width = TextWidth(size, text);
    const float left = (Canvas::kWidth - width) / 2;
    Fill({.x = left - kMargin, .y = top}, {.x = left + width + kMargin, .y = top + size + 2}, kPanel);
    Write({.x = left, .y = top + 1}, size, color, text);
}

auto Clock(uint32_t ticks) -> std::string {
    constexpr uint32_t kTicksPerSecond = 60;
    constexpr uint32_t kSecondsPerMinute = 60;
    constexpr size_t kLongest = 16;
    const uint32_t seconds = ticks / kTicksPerSecond;
    std::array<char, kLongest> text = {};
    static_cast<void>(std::snprintf(text.data(), text.size(), "%u:%02u", static_cast<unsigned>(seconds / kSecondsPerMinute),
                                    static_cast<unsigned>(seconds % kSecondsPerMinute)));
    return text.data();
}

auto StatusText(const PlaybackStatus& status) -> std::string {
    if (status.phase == Phase::kCountdown || status.phase == Phase::kTaken) {
        return "You play P" + std::to_string(status.fighter + 1) + "   3: back to the replay   4: again   F2: stop";
    }
    return "Replay: round " + std::to_string(status.round + 1) + "/" + std::to_string(status.rounds) + "  " + Clock(status.time) + "/" +
           Clock(status.length) + "  " + status.speed +
           "   1, 2: take over P1, P2   5, 6: speed   7, 8: 5 s back, on   9, 0: round back, on   F2: stop";
}

void DrawStatus(HDC device_context) {
    const PlaybackStatus status = Status();
    const bool in_replay = status.phase == Phase::kWatching || status.phase == Phase::kCountdown || status.phase == Phase::kTaken;
    if (!in_replay && status.message.empty()) { return; }
    const Canvas canvas(device_context);
    if (!canvas.ready()) { return; }
    constexpr float kSmall = 13;
    constexpr float kMiddle = 20;
    constexpr float kBig = 90;
    constexpr float kStatusTop = Canvas::kHeight - kSmall - 2;  // below the frame meter, where the game shows nothing
    constexpr float kWarningTop = 17;                           // below the keys of the training tools
    constexpr float kMessageTop = 215;
    constexpr float kCountdownTop = 260;
    if (in_replay && g_show_status) { WriteLine(kStatusTop, kSmall, kWhite, StatusText(status)); }
    if (in_replay && status.different) {
        WriteLine(kWarningTop, kSmall, kOrange, "The fight goes another way than when it was recorded");
    }
    if (!status.message.empty()) { WriteLine(kMessageTop, kMiddle, kWhite, status.message); }
    if (status.phase == Phase::kCountdown) {
        constexpr int kTicksPerSecond = 60;
        WriteLine(kCountdownTop, kBig, kWhite, std::to_string(((status.countdown - 1) / kTicksPerSecond) + 1));
    }
}

decltype(&SwapBuffers) g_real_swap = nullptr;
auto WINAPI SwapHook(HDC device_context) -> BOOL {
    DrawStatus(device_context);
    return g_real_swap(device_context);
}
auto SwapSlot() -> decltype(&SwapBuffers) { return *AsPointer<decltype(&SwapBuffers)*>(Rva(addr::kIatSwapBuffers)); }

// ---- The extension

auto Start() -> bool {
    g_folder = ReplayFolder(g_core->ini_path);
    g_folder_changed = 0;
    g_until_next_look = 0;
    if (!PlaybackStart(g_core)) { return false; }
    // Still there from the last time, if another DLL had put its own hook over ours.
    return g_real_swap != nullptr || PatchIat(addr::kIatSwapBuffers, &SwapHook, &g_real_swap);
}

auto Stop() -> bool {
    const bool stopped = PlaybackStop();
    if (g_real_swap != nullptr && SwapSlot() == &SwapHook) {
        decltype(&SwapBuffers) ours = nullptr;
        if (PatchIat(addr::kIatSwapBuffers, g_real_swap, &ours)) { g_real_swap = nullptr; }
    }
    return stopped;
}

constexpr auto kSettings = std::to_array<BsimSetting>({
    {
        .key = "status",
        .label = "Show the time and the keys on the screen",
        .note = "F2 plays the newest replay, from the main menu or the character select, and stops it.",
        .format = nullptr,
        .lowest = 0,
        .highest = 1,
        .standard = 1,
        .set = [](int32_t value) -> void { g_show_status = value != 0; },
    },
});

constexpr auto kLists = std::to_array<BsimList>({
    {
        .label = "Click on a replay to play it",
        .empty = "None yet. bsim_recorder.dll writes one after every versus match.",
        .count = []() -> uint32_t { return static_cast<uint32_t>(g_entries.size()); },
        .name = [](uint32_t index) -> const char* { return index < g_entries.size() ? g_entries[index].name.c_str() : ""; },
        .chosen = []() -> int32_t { return Status().phase != Phase::kNone ? g_chosen : -1; },
        .choose = [](uint32_t index) -> void {
            if (index >= g_entries.size()) { return; }
            g_chosen = static_cast<int32_t>(index);
            PlayReplay(g_entries[index].path);
        },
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
    .gameplay = BsimGameplay::kOffline,
    .switching = BsimSwitching::kAnytime,
    .id = BsimText<kBsimIdSize>("viewer"),
    .version = BsimText<kBsimVersionSize>(bsr::kViewerVersion),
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
    extension.tab = "Replays";
    extension.settings = bsr::kSettings.data();
    extension.setting_count = bsr::kSettings.size();
    extension.around_tick = &bsr::AroundTick;
    extension.lists = bsr::kLists.data();
    extension.list_count = bsr::kLists.size();
    return &extension;
}

// bsim_training.dll: tools for training mode, as an extension of winmm.dll. Offline only.
#include <windows.h>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <utility>

#include "addresses.h"
#include "boxes.h"
#include "bsim_extension.h"
#include "devices.h"
#include "fighters.h"
#include "frame_meter.h"
#include "hook.h"
#include "iat.h"
#include "keys.h"
#include "log.h"
#include "overlay.h"
#include "pointer.h"
#include "training_version.h"

namespace bsr {
namespace {

const BsimCore* g_core = nullptr;
OverlayOptions g_options;
bool g_outside_training = false;
bool g_in_replays = true;
bool g_show_hitstop = false;

FrameMeter g_meter;
bool g_usable = false;  // in a fight where the tools may run
bool g_paused = false;
uint32_t g_held_back = 0;  // the last tick of the game that a pause left out, by its own count
uint16_t g_clock = 0;      // of the first fighter, after the last tick
MissedPresses g_missed_presses;
const char* g_message = "";
int g_message_frames = 0;

// What we have to put back ourselves when the match goes back to its save.
struct SavedMoment {
    SavedDevices devices;
    BoxList boxes;
    FrameMeter meter;
};
SavedMoment g_saved;

void ShowMessage(const char* text) {
    constexpr int kFrames = 90;
    g_message = text;
    g_message_frames = kFrames;
}

auto MessageFor(BsimSaveResult result) -> const char* {
    switch (result) {
        case BsimSaveResult::kDone: return "";
        case BsimSaveResult::kNoRollback: return "Needs the rollback extension";
        case BsimSaveResult::kOnline: return "Not online";
        case BsimSaveResult::kNoMatch: return "No fight";
        case BsimSaveResult::kNoSave: return "Nothing saved in this round";
        case BsimSaveResult::kNotNow: return "Not now";
        // Only for slots, which this doesn't use.
        case BsimSaveResult::kNoSlot:
        case BsimSaveResult::kNoRoom: break;
    }
    return "";
}

void SaveMoment() {
    const BsimSaveResult result = g_core->save_match();
    ShowMessage(result == BsimSaveResult::kDone ? "Saved" : MessageFor(result));
    if (result != BsimSaveResult::kDone) { return; }
    g_saved.devices.Save();
    g_saved.boxes = g_boxes;
    g_saved.meter = g_meter;
}

void LoadMoment() {
    const BsimSaveResult result = g_core->load_match();
    ShowMessage(result == BsimSaveResult::kDone ? "Loaded" : MessageFor(result));
    if (result != BsimSaveResult::kDone) { return; }
    g_saved.devices.Restore();
    g_missed_presses.Forget();
    g_boxes = g_saved.boxes;
    g_meter = g_saved.meter;
    g_clock = ClockOf(CurrentFighters()[0]);
}

auto FrameOf(uintptr_t fighter) -> FighterFrame {
    const auto read = [&](uint32_t offset) -> uint16_t { return *AsPointer<const uint16_t*>(fighter + offset); };
    FighterFrame frame = {
        .action = read(addr::kFighterAction),
        .animation = read(addr::kFighterAnimation),
        .action_frame = read(addr::kFighterActionFrame),
        .hitstop = static_cast<int16_t>(read(addr::kHitstop)),
        .scene_frozen = InSceneFreeze(fighter),
        .attacking = false,
        .shot_attacking = false,
        .hurtable = false,
    };
    const uint32_t handle = HandleOf(fighter);
    for (const Box& box : std::span(g_boxes.boxes).first(g_boxes.count)) {
        const bool own = box.object == handle;
        if (box.kind == BoxKind::kHurt) { frame.hurtable = frame.hurtable || own; }
        if (box.kind != BoxKind::kAttack && box.kind != BoxKind::kThrow) { continue; }
        frame.attacking = frame.attacking || own;
        if (own) { continue; }
        const uintptr_t shot = ObjectFromHandle(box.object);
        frame.shot_attacking = frame.shot_attacking || (shot != 0 && OwnerOf(shot) == handle);
    }
    return frame;
}

void Reset() {
    g_usable = false;
    g_paused = false;
    g_missed_presses.Forget();
    g_message = "";
    g_message_frames = 0;
    g_boxes.count = 0;
    g_meter = {};
}

// The viewer jumps through a replay while it is paused: it goes back to a save, and then runs many ticks in one frame.
// So a pause only holds back the first one of each frame. The game counts its ticks itself, outside of this one.
auto HoldsBack() -> bool {
    const auto app = *AsPointer<const uint32_t*>(Rva(addr::kGameAppPtr));
    const auto tick = *AsPointer<const uint32_t*>(app + addr::kAppTicks);
    return std::exchange(g_held_back, tick) != tick;
}

// Another extension can go back to a save too. What the meter shows is then from a time that hasn't been yet.
void FollowClock() {
    const uint16_t clock = ClockOf(CurrentFighters()[0]);
    const auto passed = static_cast<uint16_t>(clock - std::exchange(g_clock, clock));
    if (passed > 1) { g_meter = {}; }
}

void HandleKeys(const TrainingKeys& keys) {
    if (keys.boxes) { g_options.boxes = !g_options.boxes; }
    if (keys.meter) { g_options.meter = !g_options.meter; }
    if (keys.save) { SaveMoment(); }
    if (keys.load) { LoadMoment(); }
    if (keys.pause) { g_paused = !g_paused; }
    if (keys.step) { g_paused = true; }
}

void __cdecl AroundTick(uintptr_t /*app*/, void(__cdecl* run_tick)()) {
    const TrainingKeys keys = ReadTrainingKeys();
    const auto usable = []() -> bool {
        return (g_outside_training || InTrainingMode() || (g_in_replays && InReplay())) && CurrentFighters()[0] != 0;
    };
    if (!usable()) {
        Reset();
        run_tick();
        return;
    }
    g_usable = true;
    if (g_message_frames > 0) { --g_message_frames; }
    HandleKeys(keys);
    if (g_paused && !keys.step && HoldsBack()) {
        g_missed_presses.Collect();
        return;
    }
    g_missed_presses.PassOn();
    BoxesBeforeTick();
    run_tick();
    if (!usable()) {
        Reset();  // the frame after this tick must not draw a fight that is gone
        return;
    }
    FollowClock();
    const auto [first, second] = CurrentFighters();
    g_meter.Add({FrameOf(first), FrameOf(second)}, g_show_hitstop);
}

// ---- Hooks

using CompareBoxesFn = void(__cdecl*)();
CompareBoxesFn g_compare_boxes = nullptr;
void __cdecl CompareBoxesHook() {
    CollectBoxes();
    g_compare_boxes();
}

decltype(&SwapBuffers) g_real_swap = nullptr;
auto CurrentMessage() -> const char* {
    if (g_message_frames > 0) { return g_message; }
    return g_paused ? "Paused" : "";
}
auto WINAPI SwapHook(HDC device_context) -> BOOL {
    if (g_usable) { DrawOverlay(device_context, g_options, g_boxes, g_meter, CurrentMessage()); }
    return g_real_swap(device_context);
}

auto SwapSlot() -> decltype(&SwapBuffers) { return *AsPointer<decltype(&SwapBuffers)*>(Rva(addr::kIatSwapBuffers)); }

auto Start() -> bool {
    if (!HookGame(addr::kCompareBoxes, &CompareBoxesHook, &g_compare_boxes, "comparing hitboxes")) { return false; }
    // Still there from the last time, if another DLL had put its own hook over ours.
    return g_real_swap != nullptr || PatchIat(addr::kIatSwapBuffers, &SwapHook, &g_real_swap);
}

auto Stop() -> bool {
    Reset();
    const bool unhooked = g_core->unhook(addr::kCompareBoxes, reinterpret_cast<void*>(&CompareBoxesHook)) != 0;
    if (g_real_swap != nullptr && SwapSlot() == &SwapHook) {
        decltype(&SwapBuffers) ours = nullptr;
        if (PatchIat(addr::kIatSwapBuffers, g_real_swap, &ours)) { g_real_swap = nullptr; }
    }
    return unhooked;
}

constexpr auto MakeCheckbox(const char* key, const char* label, const char* note, int32_t standard,
                            void(__cdecl* set)(int32_t)) -> BsimSetting {
    return {
        .key = key,
        .label = label,
        .note = note,
        .format = nullptr,
        .lowest = 0,
        .highest = 1,
        .standard = standard,
        .set = set,
    };
}

constexpr auto kSettings = std::to_array<BsimSetting>({
    MakeCheckbox("boxes", "Show hitboxes", "Red: attacks. Purple: throws. Green: where a fighter can be hit.", 1,
                 [](int32_t value) -> void { g_options.boxes = value != 0; }),
    MakeCheckbox("other_boxes", "Show the other boxes too",
                 "Gray: pushes the other fighter away. Cyan: guards. Yellow: can be thrown.", 0,
                 [](int32_t value) -> void { g_options.other_boxes = value != 0; }),
    MakeCheckbox("meter", "Show the frame meter",
                 "Green: startup. Red: active. Blue: recovery. Yellow: blocking. Orange: hit.", 1,
                 [](int32_t value) -> void { g_options.meter = value != 0; }),
    MakeCheckbox("hitstop", "Show hitstop in the frame meter",
                 "Darker cells. Pale cells are the freeze of a super move, which always shows. Neither counts as frames.", 0,
                 [](int32_t value) -> void { g_show_hitstop = value != 0; }),
    MakeCheckbox("keys", "Show the keys on the screen", kKeyHelp, 1,
                 [](int32_t value) -> void { g_options.keys = value != 0; }),
    MakeCheckbox("replays", "Also in replays", nullptr, 1,
                 [](int32_t value) -> void { g_in_replays = value != 0; }),
    MakeCheckbox("outside_training", "Also outside training mode", "In every offline fight.", 0,
                 [](int32_t value) -> void { g_outside_training = value != 0; }),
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
    .id = BsimText<kBsimIdSize>("training"),
    .version = BsimText<kBsimVersionSize>(bsr::kTrainingVersion),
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
    extension.tab = "Training";
    extension.settings = bsr::kSettings.data();
    extension.setting_count = bsr::kSettings.size();
    extension.around_tick = &bsr::AroundTick;
    return &extension;
}

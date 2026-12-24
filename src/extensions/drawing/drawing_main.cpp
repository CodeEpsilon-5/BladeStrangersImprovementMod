// bsim_drawing.dll: less waiting for the graphics driver, as an extension of winmm.dll.
#include <array>
#include <cstdint>

#include "bsim_extension.h"
#include "drawing_version.h"
#include "driver_questions.h"
#include "log.h"

namespace bsr {
namespace {

const BsimCore* g_core = nullptr;

constexpr auto kSettings = std::to_array<BsimSetting>({
    {.key = "remember_answers",
     .label = "Faster drawing",
     .note = "Asks the graphics driver each question only once. The picture stays the same.",
     .format = nullptr,
     .lowest = 0,
     .highest = 1,
     .standard = 1,
     .set = [](int32_t value) -> void { SetRememberAnswers(value != 0); },
    },
    {.key = "skip_error_checks",
     .label = "Skip graphics error checks",
     .note = "A bit faster, but the game no longer notices graphics errors.",
     .format = nullptr,
     .lowest = 0,
     .highest = 1,
     .standard = 0,
     .set = [](int32_t value) -> void { SetSkipErrorChecks(value != 0); },
    },
});

BsimExtension g_extension = {};

}  // namespace

void LogLine(const char* text) { g_core->log(text); }

}  // namespace bsr

extern "C" __declspec(dllexport) constexpr BsimDeclaration BsimExtensionDeclaration = {
    .size = sizeof(BsimDeclaration),
    .interface_version = kBsimInterface,
    .network_version = 0,  // other players don't need to know about it
    .gameplay = BsimGameplay::kUnchanged,
    .switching = BsimSwitching::kRestart,  // the game keeps the functions that it gets from us
    .id = BsimText<kBsimIdSize>("drawing"),
    .version = BsimText<kBsimVersionSize>(bsr::kDrawingVersion),
};

extern "C" __declspec(dllexport) auto __cdecl BsimLoad(const BsimCore* core) -> const BsimExtension* {
    bsr::g_core = core;
    BsimExtension& extension = bsr::g_extension;
    extension.size = sizeof(extension);
    extension.working = bsr::DriverQuestionsInit() ? 1 : 0;
    extension.tab = "Drawing";
    extension.settings = bsr::kSettings.data();
    extension.setting_count = bsr::kSettings.size();
    return &extension;
}

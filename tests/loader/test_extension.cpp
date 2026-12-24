// Small extensions for the loader test, made from this file with different options: ID, GAMEPLAY, SWITCHING, and
// CRASH for one that crashes the game while it starts, or STUCK for one that never undoes anything. NAMES
// adds a setting with these names for its three numbers.
#include <cstdio>
#include <cstdlib>

#include "../../src/shared/addresses.h"
#include "../../src/shared/bsim_extension.h"

#ifndef FUNCTION
#define FUNCTION kPlayerDevice
#endif

namespace {
const BsimCore* g_core;
void Say(const char* what) {
    char line[100];
    snprintf(line, sizeof(line), ID ": %s", what);
    g_core->log(line);
}
int g_ticks = 0;
// What the test asked for: 1 saves and 2 loads before the next tick, 3 saves after it.
int g_request = 0, g_result = -1;
int32_t SaveOrLoad(int request) { return int32_t(request == 2 ? g_core->load_match() : g_core->save_match()); }
void AroundTick(uintptr_t, void (*run_tick)()) {
    if (++g_ticks == 1) Say("before the first tick");
    const int request = g_request;
    g_request = 0;
    if (request == 1 || request == 2) g_result = SaveOrLoad(request);
    run_tick();
    if (request == 3) g_result = SaveOrLoad(request);
    if (g_ticks == 1) Say("after the first tick");
}
using DeviceFn = uint32_t(__fastcall*)(uint32_t player);
DeviceFn g_real;
uint32_t __fastcall Device(uint32_t player) { return g_real(player) + 1000; }
int32_t SetActive(int32_t active) {
    Say(active ? "on" : "off");
    void* detour = reinterpret_cast<void*>(&Device);
#ifdef STUCK
    if (!active) return 0;
#endif
    return active ? g_core->hook(bsr::addr::FUNCTION, detour, reinterpret_cast<void**>(&g_real), ID)
                  : g_core->unhook(bsr::addr::FUNCTION, detour);
}
constexpr bool kAnytime = BsimSwitching::SWITCHING == BsimSwitching::kAnytime;
#ifdef NAMES
void Set(int32_t) {}
const BsimSetting kSetting = {.key = "list", .label = "List", .lowest = -1, .highest = 1, .set = &Set};
const char* const kNames[] = {"One", "Two", "Three", "Four"};
const BsimChoices kChoices[] = {NAMES};
#endif
BsimExtension g_extension;
}  // namespace

extern "C" __declspec(dllexport) constexpr BsimDeclaration BsimExtensionDeclaration = {
    .size = sizeof(BsimDeclaration), .interface_version = kBsimInterface, .network_version = BsimGameplay::GAMEPLAY == BsimGameplay::kOffline ? 0 : 4,
    .gameplay = BsimGameplay::GAMEPLAY, .switching = BsimSwitching::SWITCHING,
    .id = BsimText<kBsimIdSize>(ID), .version = BsimText<kBsimVersionSize>("2.0")};
extern "C" __declspec(dllexport) void TestAsk(int request) { g_request = request; }
extern "C" __declspec(dllexport) int TestResult() { return g_result; }
extern "C" __declspec(dllexport) const BsimExtension* BsimLoad(const BsimCore* core) {
    g_core = core;
    Say("loaded");
#ifdef CRASH
    *reinterpret_cast<volatile int*>(4) = 0;
#endif
    g_extension = {.size = sizeof(g_extension), .working = 1, .set_active = kAnytime ? &SetActive : nullptr, .around_tick = &AroundTick};
#ifdef NAMES
    g_extension.settings = &kSetting;
    g_extension.setting_count = 1;
    g_extension.choices = kChoices;
    g_extension.choice_count = sizeof(kChoices) / sizeof(kChoices[0]);
#endif
    return &g_extension;
}

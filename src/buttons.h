#pragma once
#include <cstdint>

namespace bsr {

// What the fight reads for one player on one tick: the game's own function 0x670910 turns
// the player's device plus the live state of any rebound keys into these three masks.
struct Buttons {
    uint32_t held, pressed, released;
};

// Replaces the game's button reader. `read` gets the device object and the live value, and
// returns what the fight should see. This is also the place where netplay will feed inputs.
using ButtonFilter = Buttons (*)(uintptr_t device, const Buttons& live);
auto ButtonsInit(ButtonFilter filter) -> bool;

// The device player 0 or 1 plays with, and what it holds right now, unfiltered.
auto PlayerDevice(int player) -> uintptr_t;
auto ReadLiveButtons(uintptr_t device) -> Buttons;
auto ReadLiveButtons(uintptr_t device, uintptr_t key_table) -> Buttons;

}  // namespace bsr

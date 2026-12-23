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
bool ButtonsInit(ButtonFilter filter);

// The device player 0 or 1 plays with, and what it holds right now, unfiltered.
uintptr_t PlayerDevice(int player);
Buttons ReadLiveButtons(uintptr_t device);
Buttons ReadLiveButtons(uintptr_t device, uintptr_t key_table);

}  // namespace bsr

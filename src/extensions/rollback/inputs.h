#pragma once
#include <cstdint>
#include <vector>

#include "buttons.h"

namespace bsr {

// Everything the fight reads from the outside during one tick.
struct TickInputs {
    static constexpr int kDevices = 8;
    static constexpr uint32_t kDeviceBytes = 0x1E8;  // everything before the device's queue lock
    struct ButtonRead {
        uintptr_t device;
        Buttons value;
    };
    uint8_t device[kDevices][kDeviceBytes] = {};
    uint8_t mouse[16] = {};
    std::vector<ButtonRead> buttons;  // in the order the fight asked
};

struct InputCounts {
    int unrecorded = 0;  // replay reads that had no recorded counterpart
    int overruled = 0;   // replay reads where the live value would have been different
};

auto InputsInit() -> bool;

// Call right before a tick, and InputsLive() right after it.
void InputsRecord(TickInputs& into);
void InputsReplay(const TickInputs& from);
void InputsLive();
// For netplay: the tick sees exactly these buttons, whatever the devices say. Other devices
// read as idle. The rest of the devices' state is recorded into `rest`, or replayed from it.
struct PlayerButtons {
    uintptr_t device[2];
    Buttons value[2];
};
void InputsForce(const PlayerButtons& buttons, TickInputs& rest, bool replay);
auto TakeInputCounts() -> InputCounts;  // since the last call

}  // namespace bsr

#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "buttons.h"

namespace bsr {

// Everything the fight reads from the outside during one tick.
struct TickInputs {
    static constexpr size_t kDevices = 8;
    static constexpr uint32_t kDeviceBytes = 0x1E8;  // everything before the device's queue lock
    static constexpr size_t kMouseBytes = 16;
    struct ButtonRead {
        uintptr_t device;
        Buttons value;
    };
    std::array<std::array<uint8_t, kDeviceBytes>, kDevices> device = {};
    std::array<uint8_t, kMouseBytes> mouse = {};
    std::vector<ButtonRead> buttons;  // in the order the fight asked
};

struct InputCounts {
    int unrecorded = 0;  // replay reads that had no recorded counterpart
    int overruled = 0;   // replay reads where the live value would have been different
};

auto InputsInit() -> bool;

// Call right before a tick, and InputsLive() right after it.
void InputsRecord(TickInputs& inputs);
void InputsReplay(const TickInputs& inputs);
void InputsLive();
// For netplay: the tick sees exactly these buttons, whatever the devices say. Other devices
// read as idle. The rest of the devices' state is recorded into `rest`, or replayed from it.
struct PlayerButtons {
    std::array<uintptr_t, 2> device;
    std::array<Buttons, 2> value;
};
void InputsForce(const PlayerButtons& buttons, TickInputs& rest, bool replay);
auto TakeInputCounts() -> InputCounts;  // since the last call

}  // namespace bsr

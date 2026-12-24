#pragma once
#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "fighters.h"

namespace bsr {

// The buttons as the game last saw them. Saving the match leaves them out, because online they come from somewhere
// else. Without them, a button that was held at the save can count as pressed anew after going back.
class SavedDevices {
public:
    void Save();
    void Restore() const;

private:
    static constexpr size_t kSize = 0x1E8;  // up to the queue of events from the keyboard or controller
    struct Device {
        uintptr_t address = 0;
        std::array<uint8_t, kSize> state = {};
    };
    std::array<Device, kFighterCount> m_devices;
};

// Button presses from the frames that a pause leaves out. The game goes on reading the buttons then, and a press only
// counts in the frame it was read in. So without this, the next step would see the button as held since long ago.
class MissedPresses {
public:
    // In a frame that is left out.
    void Collect();
    // Before a tick. A button counts as pressed only if it is still down.
    void PassOn();
    void Forget();

private:
    static constexpr size_t kDeviceSlots = 8;
    static constexpr size_t kKeyCount = 0xCF;
    struct Buttons {
        uint32_t pressed = 0;
        uint32_t released = 0;
    };
    // Of a keyboard or controller itself. The fight also looks at these, for keys that the player has changed.
    struct Keys {
        uintptr_t address = 0;
        std::array<bool, kKeyCount> pressed = {};
        std::array<bool, kKeyCount> released = {};
    };
    auto KeysOf(uintptr_t address) -> Keys&;

    std::array<Buttons, kDeviceSlots> m_buttons;
    std::vector<Keys> m_keys;
    bool m_any = false;
};

}  // namespace bsr

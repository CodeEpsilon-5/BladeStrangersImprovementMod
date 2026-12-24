#include "inputs.h"

#include <cstring>

#include "addresses.h"
#include "log.h"
#include "pointer.h"
#include "rtti.h"

namespace bsr {
namespace {

TickInputs* g_record = nullptr;
const TickInputs* g_replay = nullptr;
bool g_force = false;
PlayerButtons g_forced;
size_t g_next = 0;
InputCounts g_counts;

auto Device(size_t index) -> uintptr_t {
    uintptr_t mgr = *AsPointer<uint32_t*>(Rva(addr::kInputManagerPtr));
    if (mgr == 0) { return 0; }
    uintptr_t dev = AsPointer<uint32_t*>(mgr + addr::kInputDevicesOffset)[index];
    return dev != 0 && Readable(dev, TickInputs::kDeviceBytes) ? dev : 0;
}

auto Filter(uintptr_t device, const Buttons& live) -> Buttons {
    if (g_force) {
        for (size_t i = 0; i < g_forced.device.size(); ++i) {
            if (g_forced.device[i] == device) { return g_forced.value[i]; }
        }
        if (live.held != 0) { ++g_counts.unrecorded; }
        return {};
    }
    if (g_record != nullptr) { g_record->buttons.push_back({device, live}); }
    if (g_replay == nullptr) { return live; }
    if (g_next >= g_replay->buttons.size() || g_replay->buttons[g_next].device != device) {
        ++g_counts.unrecorded;
        return live;
    }
    const Buttons& recorded = g_replay->buttons[g_next++].value;
    if (std::memcmp(&recorded, &live, sizeof(live)) != 0) { ++g_counts.overruled; }
    return recorded;
}

}  // namespace

auto InputsInit() -> bool { return ButtonsInit(&Filter); }

void InputsRecord(TickInputs& inputs) {
    for (size_t i = 0; i < TickInputs::kDevices; ++i) {
        if (uintptr_t dev = Device(i)) {
            std::memcpy(inputs.device[i].data(), AsPointer<void*>(dev), TickInputs::kDeviceBytes);
        }
    }
    std::memcpy(inputs.mouse.data(), AsPointer<void*>(Rva(addr::kMouseState)), sizeof(inputs.mouse));
    inputs.buttons.clear();
    g_record = &inputs;
    g_replay = nullptr;
}

void InputsReplay(const TickInputs& inputs) {
    for (size_t i = 0; i < TickInputs::kDevices; ++i) {
        if (uintptr_t dev = Device(i)) {
            std::memcpy(AsPointer<void*>(dev), inputs.device[i].data(), TickInputs::kDeviceBytes);
        }
    }
    std::memcpy(AsPointer<void*>(Rva(addr::kMouseState)), inputs.mouse.data(), sizeof(inputs.mouse));
    g_record = nullptr;
    g_replay = &inputs;
    g_next = 0;
}

void InputsLive() {
    g_record = nullptr;
    g_replay = nullptr;
    g_force = false;
}

void InputsForce(const PlayerButtons& buttons, TickInputs& rest, bool replay) {
    replay ? InputsReplay(rest) : InputsRecord(rest);
    g_forced = buttons;
    g_force = true;
}

auto TakeInputCounts() -> InputCounts {
    InputCounts counts = g_counts;
    g_counts = {};
    return counts;
}

}  // namespace bsr

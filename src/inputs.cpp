#include "inputs.h"

#include <cstring>

#include "addresses.h"
#include "log.h"
#include "rtti.h"

namespace bsr {
namespace {

TickInputs* g_record = nullptr;
const TickInputs* g_replay = nullptr;
bool g_force = false;
PlayerButtons g_forced;
size_t g_next = 0;
InputCounts g_counts;

uintptr_t Device(int i) {
    uintptr_t mgr = *reinterpret_cast<uint32_t*>(Rva(addr::kInputManagerPtr));
    if (!mgr) return 0;
    uintptr_t dev = reinterpret_cast<uint32_t*>(mgr + addr::kInputDevicesOffset)[i];
    return dev && Readable(dev, TickInputs::kDeviceBytes) ? dev : 0;
}

Buttons Filter(uintptr_t device, const Buttons& live) {
    if (g_force) {
        for (int i = 0; i < 2; ++i)
            if (g_forced.device[i] == device) return g_forced.value[i];
        if (live.held) ++g_counts.unrecorded;
        return {};
    }
    if (g_record) g_record->buttons.push_back({device, live});
    if (!g_replay) return live;
    if (g_next >= g_replay->buttons.size() || g_replay->buttons[g_next].device != device) {
        ++g_counts.unrecorded;
        return live;
    }
    const Buttons& recorded = g_replay->buttons[g_next++].value;
    if (std::memcmp(&recorded, &live, sizeof(live)) != 0) ++g_counts.overruled;
    return recorded;
}

}  // namespace

bool InputsInit() { return ButtonsInit(&Filter); }

void InputsRecord(TickInputs& t) {
    for (int i = 0; i < TickInputs::kDevices; ++i)
        if (uintptr_t dev = Device(i)) std::memcpy(t.device[i], reinterpret_cast<void*>(dev), TickInputs::kDeviceBytes);
    std::memcpy(t.mouse, reinterpret_cast<void*>(Rva(addr::kMouseState)), sizeof(t.mouse));
    t.buttons.clear();
    g_record = &t;
    g_replay = nullptr;
}

void InputsReplay(const TickInputs& t) {
    for (int i = 0; i < TickInputs::kDevices; ++i)
        if (uintptr_t dev = Device(i)) std::memcpy(reinterpret_cast<void*>(dev), t.device[i], TickInputs::kDeviceBytes);
    std::memcpy(reinterpret_cast<void*>(Rva(addr::kMouseState)), t.mouse, sizeof(t.mouse));
    g_record = nullptr;
    g_replay = &t;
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

InputCounts TakeInputCounts() {
    InputCounts c = g_counts;
    g_counts = {};
    return c;
}

}  // namespace bsr

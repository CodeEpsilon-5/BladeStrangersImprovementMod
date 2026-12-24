#include "devices.h"

#include <algorithm>
#include <cstring>

#include "addresses.h"
#include "log.h"
#include "pointer.h"

namespace bsr {
namespace {

constexpr uint32_t kPlayerSlots = 8;

// The device that a player fights with, or 0.
auto PlayerDevice(size_t player) -> uintptr_t {
    const auto app = *AsPointer<const uint32_t*>(Rva(addr::kGameAppPtr));
    const auto manager = *AsPointer<const uint32_t*>(Rva(addr::kInputManagerPtr));
    if (app == 0 || manager == 0) { return 0; }
    const auto battle = *AsPointer<const uint32_t*>(app + addr::kAppBattle);
    if (battle == 0) { return 0; }
    const auto index = *AsPointer<const uint32_t*>(battle + (player * addr::kBattlePlayerSize) + addr::kBattlePlayerDevice);
    if (index >= kPlayerSlots) { return 0; }  // the computer has none
    return *AsPointer<const uint32_t*>(manager + addr::kInputPlayersOffset + (index * sizeof(uint32_t)));
}

auto InputManager() -> uintptr_t { return *AsPointer<const uint32_t*>(Rva(addr::kInputManagerPtr)); }

auto DeviceInSlot(size_t slot) -> uintptr_t {
    const uintptr_t manager = InputManager();
    if (manager == 0) { return 0; }
    return *AsPointer<const uint32_t*>(manager + addr::kInputDevicesOffset + (slot * sizeof(uint32_t)));
}

// Every keyboard, mouse and controller that is connected.
template <class Visit>
void ForEachHardware(Visit visit) {
    const uintptr_t manager = InputManager();
    if (manager == 0) { return; }
    for (uint32_t kind = 0; kind < addr::kHardwareKinds; ++kind) {
        const uintptr_t list = manager + addr::kInputHardwareOffset + (kind * addr::kHardwareListSize);
        const uint32_t end = *AsPointer<const uint32_t*>(list + sizeof(uint32_t));
        for (uint32_t entry = *AsPointer<const uint32_t*>(list); entry != end; entry += sizeof(uint32_t)) {
            const uint32_t item = *AsPointer<const uint32_t*>(entry);
            const uint32_t hardware = item != 0 ? *AsPointer<const uint32_t*>(item + addr::kHardwareKeys) : 0;
            if (hardware != 0) { visit(hardware); }
        }
    }
}

}  // namespace

void SavedDevices::Save() {
    for (size_t i = 0; i < kFighterCount; ++i) {
        Device& device = m_devices[i];
        device.address = PlayerDevice(i);
        if (device.address != 0) { std::memcpy(device.state.data(), AsPointer<const void*>(device.address), kSize); }
    }
}

void SavedDevices::Restore() const {
    for (size_t i = 0; i < kFighterCount; ++i) {
        const Device& device = m_devices[i];
        // The player may have changed the controller since.
        if (device.address == 0 || device.address != PlayerDevice(i)) { continue; }
        std::memcpy(AsPointer<void*>(device.address), device.state.data(), kSize);
    }
}

auto MissedPresses::KeysOf(uintptr_t address) -> Keys& {
    const auto found = std::ranges::find(m_keys, address, &Keys::address);
    if (found != m_keys.end()) { return *found; }
    m_keys.push_back({.address = address});
    return m_keys.back();
}

void MissedPresses::Collect() {
    m_any = true;
    for (size_t slot = 0; slot < kDeviceSlots; ++slot) {
        const uintptr_t device = DeviceInSlot(slot);
        if (device == 0) { continue; }
        m_buttons[slot].pressed |= *AsPointer<const uint32_t*>(device + addr::kDevicePressed);
        m_buttons[slot].released |= *AsPointer<const uint32_t*>(device + addr::kDeviceReleased);
    }
    ForEachHardware([this](uintptr_t hardware) -> void {
        Keys& keys = KeysOf(hardware);
        const auto* pressed = AsPointer<const uint8_t*>(hardware + addr::kKeysPressed);
        const auto* released = AsPointer<const uint8_t*>(hardware + addr::kKeysReleased);
        for (size_t i = 0; i < kKeyCount; ++i) {
            keys.pressed[i] = keys.pressed[i] || pressed[i] != 0;
            keys.released[i] = keys.released[i] || released[i] != 0;
        }
    });
}

void MissedPresses::PassOn() {
    if (!m_any) { return; }
    for (size_t slot = 0; slot < kDeviceSlots; ++slot) {
        const uintptr_t device = DeviceInSlot(slot);
        if (device == 0) { continue; }
        const uint32_t held = *AsPointer<const uint32_t*>(device + addr::kDeviceHeld);
        *AsPointer<uint32_t*>(device + addr::kDevicePressed) |= m_buttons[slot].pressed & held;
        *AsPointer<uint32_t*>(device + addr::kDeviceReleased) |= m_buttons[slot].released & ~held;
    }
    ForEachHardware([this](uintptr_t hardware) -> void {
        const Keys& keys = KeysOf(hardware);
        const auto* held = AsPointer<const uint8_t*>(hardware + addr::kKeysHeld);
        auto* pressed = AsPointer<uint8_t*>(hardware + addr::kKeysPressed);
        auto* released = AsPointer<uint8_t*>(hardware + addr::kKeysReleased);
        for (size_t i = 0; i < kKeyCount; ++i) {
            if (keys.pressed[i] && held[i] != 0) { pressed[i] = 1; }
            if (keys.released[i] && held[i] == 0) { released[i] = 1; }
        }
    });
    Forget();
}

void MissedPresses::Forget() {
    m_buttons = {};
    m_keys.clear();
    m_any = false;
}

}  // namespace bsr

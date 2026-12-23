#pragma once
#include <atomic>

namespace bsr {

// What the player can change in the menu while the game runs. Read these from any thread, at
// any time. The menu changes them and calls SettingsSave, which writes bsrollback.ini.
struct Settings {
    static constexpr int kMaxInputDelay = 8, kMaxRollback = 7;

    // [netplay]
    std::atomic<int> input_delay{2};          // ticks, 0..8, local to each player; may change mid-match
    std::atomic<int> max_rollback{7};         // ticks, 1..7; read when a round starts
    std::atomic<bool> rollback_enabled{true};  // read when a round starts
    // [menu]
    std::atomic<int> menu_key{0x70};  // virtual key code, F1
    std::atomic<bool> notifications{true};
    std::atomic<int> menu_scale{100};  // percent, 75..200
};
extern Settings g_settings;

void SettingsLoad(const wchar_t* ini);  // also remembers the path for SettingsSave
void SettingsSave();

// Keys the player can open the menu with: not Escape, nor F3 to F9 in builds where they run tests.
auto UsableMenuKey(int key_code) -> bool;

}  // namespace bsr

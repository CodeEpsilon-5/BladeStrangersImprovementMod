#pragma once
#include <atomic>

namespace bsr {

// What the player can change in the menu while the game runs. Read these from any thread, at
// any time. The menu changes them and calls SettingsSave, which writes bsrollback.ini.
// Extensions have their own settings: see extensions.h.
struct Settings {
    // [menu]
    std::atomic<int> menu_key{0x70};  // virtual key code, F1
    std::atomic<bool> notifications{true};
    std::atomic<int> menu_scale{100};  // percent, 75..200
};
extern Settings g_settings;

void SettingsLoad(const wchar_t* ini);  // also remembers the path for SettingsSave
void SettingsSave();

// One number of the ini, for the settings of extensions. Writes only what changed.
auto IniRead(const char* section, const char* key, int standard, int lowest, int highest) -> int;
void IniWrite(const char* section, const char* key, int value);

// Keys the player can open the menu with: not Escape, nor F3 to F9 in builds where they run tests.
auto UsableMenuKey(int key_code) -> bool;

}  // namespace bsr

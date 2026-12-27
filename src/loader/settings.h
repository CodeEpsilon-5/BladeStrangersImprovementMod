#pragma once
#include <atomic>

namespace bsr {

// What the player can change in the menu while the game runs. Read these from any thread, at
// any time. The menu changes them and calls SettingsSave, which writes bsrollback.ini.
// Extensions have their own settings: see extensions.h.
constexpr int kF1 = 0x70;  // VK_F1
constexpr int kSmallestScale = 75, kUsualScale = 100, kLargestScale = 200;
// Of the menu's window, in pixels on a screen with 1080 lines and at the usual scale.
constexpr int kSmallestWidth = 360, kUsualWidth = 680, kLargestWidth = 7680;
constexpr int kSmallestHeight = 220, kUsualHeight = 460, kLargestHeight = 4320;
struct Settings {
    // [menu]
    std::atomic<int> menu_key{kF1};  // virtual key code
    std::atomic<bool> notifications{true};
    std::atomic<bool> check_updates{true};  // when the game starts
    std::atomic<int> menu_scale{kUsualScale};  // percent
    std::atomic<int> menu_width{kUsualWidth}, menu_height{kUsualHeight};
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

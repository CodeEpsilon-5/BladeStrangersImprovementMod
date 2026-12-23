#include "settings.h"

#include <windows.h>

#include <algorithm>

namespace bsr {

Settings g_settings;

namespace {

wchar_t g_path[MAX_PATH];

int Read(const wchar_t* section, const wchar_t* key, int def, int lo, int hi) {
    return std::clamp(static_cast<int>(GetPrivateProfileIntW(section, key, def, g_path)), lo, hi);
}

void Write(const wchar_t* section, const wchar_t* key, int value) {
    // Only what changed, so the file isn't rewritten for nothing.
    if (static_cast<int>(GetPrivateProfileIntW(section, key, value - 1, g_path)) == value) return;
    wchar_t text[16];
    wsprintfW(text, L"%d", value);
    WritePrivateProfileStringW(section, key, text, g_path);
}

}  // namespace

bool UsableMenuKey(int vk) {
    if (vk <= VK_XBUTTON2 || vk >= 0xFF || vk == VK_ESCAPE || vk == VK_RETURN) return false;
    return !BSR_TESTS || vk < VK_F3 || vk > VK_F9;
}

void SettingsLoad(const wchar_t* ini) {
    lstrcpynW(g_path, ini, MAX_PATH);
    Settings& s = g_settings;
    s.input_delay = Read(L"netplay", L"input_delay", s.input_delay, 0, Settings::kMaxInputDelay);
    s.max_rollback = Read(L"netplay", L"max_rollback", s.max_rollback, 1, Settings::kMaxRollback);
    s.rollback_enabled = Read(L"netplay", L"rollback_enabled", s.rollback_enabled, 0, 1) != 0;
    s.notifications = Read(L"menu", L"notifications", s.notifications, 0, 1) != 0;
    s.menu_scale = Read(L"menu", L"scale", s.menu_scale, 75, 200);
    int key = Read(L"menu", L"key", s.menu_key, 0, 0xFF);
    if (UsableMenuKey(key)) s.menu_key = key;
}

void SettingsSave() {
    const Settings& s = g_settings;
    Write(L"netplay", L"input_delay", s.input_delay);
    Write(L"netplay", L"max_rollback", s.max_rollback);
    Write(L"netplay", L"rollback_enabled", s.rollback_enabled);
    Write(L"menu", L"notifications", s.notifications);
    Write(L"menu", L"scale", s.menu_scale);
    Write(L"menu", L"key", s.menu_key);
}

}  // namespace bsr

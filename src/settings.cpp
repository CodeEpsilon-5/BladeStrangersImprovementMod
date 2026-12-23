#include "settings.h"

#include <windows.h>

#include <algorithm>

namespace bsr {

Settings g_settings;

namespace {

wchar_t g_path[MAX_PATH];

auto Read(const wchar_t* section, const wchar_t* key, int def, int lowest, int highest) -> int {
    return std::clamp(static_cast<int>(GetPrivateProfileIntW(section, key, def, g_path)), lowest, highest);
}

void Write(const wchar_t* section, const wchar_t* key, int value) {
    // Only what changed, so the file isn't rewritten for nothing.
    if (static_cast<int>(GetPrivateProfileIntW(section, key, value - 1, g_path)) == value) return;
    wchar_t text[16];
    wsprintfW(text, L"%d", value);
    WritePrivateProfileStringW(section, key, text, g_path);
}

}  // namespace

auto UsableMenuKey(int key_code) -> bool {
    if (key_code <= VK_XBUTTON2 || key_code >= 0xFF || key_code == VK_ESCAPE || key_code == VK_RETURN) return false;
    return !BSR_TESTS || key_code < VK_F3 || key_code > VK_F9;
}

void SettingsLoad(const wchar_t* ini) {
    lstrcpynW(g_path, ini, MAX_PATH);
    Settings& settings = g_settings;
    settings.input_delay = Read(L"netplay", L"input_delay", settings.input_delay, 0, Settings::kMaxInputDelay);
    settings.max_rollback = Read(L"netplay", L"max_rollback", settings.max_rollback, 1, Settings::kMaxRollback);
    settings.rollback_enabled = Read(L"netplay", L"rollback_enabled", settings.rollback_enabled, 0, 1) != 0;
    settings.notifications = Read(L"menu", L"notifications", settings.notifications, 0, 1) != 0;
    settings.menu_scale = Read(L"menu", L"scale", settings.menu_scale, 75, 200);
    int key = Read(L"menu", L"key", settings.menu_key, 0, 0xFF);
    if (UsableMenuKey(key)) settings.menu_key = key;
}

void SettingsSave() {
    const Settings& settings = g_settings;
    Write(L"netplay", L"input_delay", settings.input_delay);
    Write(L"netplay", L"max_rollback", settings.max_rollback);
    Write(L"netplay", L"rollback_enabled", settings.rollback_enabled);
    Write(L"menu", L"notifications", settings.notifications);
    Write(L"menu", L"scale", settings.menu_scale);
    Write(L"menu", L"key", settings.menu_key);
}

}  // namespace bsr

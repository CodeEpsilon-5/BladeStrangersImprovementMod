#include "settings.h"

#include <windows.h>

#include <algorithm>
#include <array>
#include <string>
#include <string_view>

namespace bsr {

Settings g_settings;

namespace {

constexpr size_t kNumberSize = 16;     // as text
constexpr int kLastKeyCode = 0xFF;  // not a key itself

std::array<wchar_t, MAX_PATH> g_path;

auto Read(const wchar_t* section, const wchar_t* key, int def, int lowest, int highest) -> int {
    return std::clamp(static_cast<int>(GetPrivateProfileIntW(section, key, def, g_path.data())), lowest, highest);
}

void Write(const wchar_t* section, const wchar_t* key, int value) {
    // Only what changed, so the file isn't rewritten for nothing.
    const auto written = static_cast<int>(GetPrivateProfileIntW(section, key, value - 1, g_path.data()));
    if (written == value) { return; }
    std::array<wchar_t, kNumberSize> text;
    wsprintfW(text.data(), L"%d", value);
    WritePrivateProfileStringW(section, key, text.data(), g_path.data());
}

auto Wide(std::string_view ascii) -> std::wstring { return {ascii.begin(), ascii.end()}; }

}  // namespace

auto IniRead(const char* section, const char* key, int standard, int lowest, int highest) -> int {
    return Read(Wide(section).c_str(), Wide(key).c_str(), standard, lowest, highest);
}

void IniWrite(const char* section, const char* key, int value) { Write(Wide(section).c_str(), Wide(key).c_str(), value); }

auto UsableMenuKey(int key_code) -> bool {
    if (key_code <= VK_XBUTTON2 || key_code >= kLastKeyCode || key_code == VK_ESCAPE || key_code == VK_RETURN) {
        return false;
    }
    return !BSR_TESTS || key_code < VK_F3 || key_code > VK_F9;
}

void SettingsLoad(const wchar_t* ini) {
    lstrcpynW(g_path.data(), ini, MAX_PATH);
    Settings& settings = g_settings;
    settings.notifications = Read(L"menu", L"notifications", static_cast<int>(settings.notifications), 0, 1) != 0;
    settings.check_updates = Read(L"menu", L"check_updates", static_cast<int>(settings.check_updates), 0, 1) != 0;
    settings.menu_scale = Read(L"menu", L"scale", settings.menu_scale, kSmallestScale, kLargestScale);
    settings.menu_width = Read(L"menu", L"width", settings.menu_width, kSmallestWidth, kLargestWidth);
    settings.menu_height = Read(L"menu", L"height", settings.menu_height, kSmallestHeight, kLargestHeight);
    int key = Read(L"menu", L"key", settings.menu_key, 0, kLastKeyCode);
    if (UsableMenuKey(key)) { settings.menu_key = key; }
}

void SettingsSave() {
    const Settings& settings = g_settings;
    Write(L"menu", L"notifications", static_cast<int>(settings.notifications));
    Write(L"menu", L"check_updates", static_cast<int>(settings.check_updates));
    Write(L"menu", L"scale", settings.menu_scale);
    Write(L"menu", L"width", settings.menu_width);
    Write(L"menu", L"height", settings.menu_height);
    Write(L"menu", L"key", settings.menu_key);
}

}  // namespace bsr

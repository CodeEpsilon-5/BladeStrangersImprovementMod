#include "menu.h"

#include <GL/gl.h>
#include <windowsx.h>

#include <backends/imgui_impl_opengl3.h>
#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <deque>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <vector>

#include "extensions.h"
#include "hud_view.h"
#include "import.h"
#include "loader_version.h"
#include "lobby.h"
#include "log.h"
#include "match_wins.h"
#include "pointer.h"
#include "rematch.h"
#include "settings.h"
#include "update_check.h"
#include "update_view.h"

namespace bsr {
namespace {

constexpr size_t kMostMessages = 1000;     // waiting for the next frame
constexpr LPARAM kWasDown = 1 << 30;       // WM_KEYDOWN: a repeat
constexpr BYTE kKeyDown = 0x80;            // GetKeyboardState
constexpr int kScanCodeShift = 16, kExtendedShift = 24;  // GetKeyNameText
constexpr size_t kNameSize = 64, kNoteSize = 256;
constexpr size_t kMostNotes = 6;           // on the screen
constexpr size_t kMostContexts = 20;       // of OpenGL that the menu starts over in
constexpr int kMostErrors = 10;            // of OpenGL to clear before drawing
constexpr UINT kFontNameRoom = 32;         // for the folder and file of a font

std::atomic<bool> g_open{false};
std::atomic<bool> g_picking_key{false};  // the next key press becomes the menu key

// ---- Window messages. They may arrive on another thread, so they are queued for MenuDraw.

struct Message {
    UINT msg;
    WPARAM w;
    LPARAM l;
};
std::mutex g_message_lock;
std::vector<Message> g_messages;
HWND g_window = nullptr;
WNDPROC g_game_proc = nullptr;
bool g_unicode = false;

void Queue(UINT msg, WPARAM wparam, LPARAM lparam) {
    std::lock_guard hold(g_message_lock);
    if (g_messages.size() < kMostMessages) { g_messages.push_back({msg, wparam, lparam}); }
}

auto ToGame(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) -> LRESULT {
    return g_unicode ? CallWindowProcW(g_game_proc, window, msg, wparam, lparam) : CallWindowProcA(g_game_proc, window, msg, wparam, lparam);
}

auto CALLBACK WindowProc(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) -> LRESULT {
    bool open = g_open;
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            bool repeat = (lparam & kWasDown) != 0;
            if (g_picking_key && !repeat) {
                Queue(msg, wparam, lparam);
                return 0;
            }
            const int menu_key = g_settings.menu_key;
            if (const auto key_code = int(wparam); key_code == menu_key) {
                if (!repeat) { Queue(msg, wparam, lparam); }
                return 0;
            }
            if (!open) { break; }
            Queue(msg, wparam, lparam);
            if (msg == WM_SYSKEYDOWN) {
                break;  // Alt+F4 and Alt+Enter keep working
            }
            return 0;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP:
            // The game gets these too, or a key held while the menu opened would stay down.
        case WM_KILLFOCUS:
            Queue(msg, wparam, lparam);
            break;
        case WM_CHAR:
            if (open) { return 0; }
            break;
        case WM_MOUSEMOVE:
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            if (open) { Queue(msg, wparam, lparam); }
            break;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_MOUSEWHEEL:
            if (!open) { break; }
            Queue(msg, wparam, lparam);
            return 0;
        case WM_SETCURSOR:
            if (!open || LOWORD(lparam) != HTCLIENT) { break; }
            SetCursor(nullptr);  // the menu draws its own
            return TRUE;
        default:
            break;
    }
    return ToGame(window, msg, wparam, lparam);
}

void WatchWindow(HWND window) {
    if (window == g_window) { return; }
    g_window = window;
    g_unicode = IsWindowUnicode(window) != 0;
    // The procedure may be called before SetWindowLong returns, so it is stored first.
    g_game_proc = AsPointer<WNDPROC>(g_unicode ? GetWindowLongPtrW(window, GWLP_WNDPROC)
                                             : GetWindowLongPtrA(window, GWLP_WNDPROC));
    auto ours = reinterpret_cast<LONG_PTR>(&WindowProc);
    g_unicode ? SetWindowLongPtrW(window, GWLP_WNDPROC, ours) : SetWindowLongPtrA(window, GWLP_WNDPROC, ours);
}

auto KeyFor(int key_code) -> ImGuiKey {
    switch (key_code) {
        case VK_TAB: return ImGuiKey_Tab;
        case VK_LEFT: return ImGuiKey_LeftArrow;
        case VK_RIGHT: return ImGuiKey_RightArrow;
        case VK_UP: return ImGuiKey_UpArrow;
        case VK_DOWN: return ImGuiKey_DownArrow;
        case VK_PRIOR: return ImGuiKey_PageUp;
        case VK_NEXT: return ImGuiKey_PageDown;
        case VK_SPACE: return ImGuiKey_Space;
        case VK_RETURN: return ImGuiKey_Enter;
        case VK_ESCAPE: return ImGuiKey_Escape;
        default: return ImGuiKey_None;
    }
}

auto KeyName(int key_code) -> std::string {
    UINT scan = MapVirtualKeyW(UINT(key_code), MAPVK_VK_TO_VSC);
    bool extended = (key_code >= VK_PRIOR && key_code <= VK_DOWN) || key_code == VK_INSERT || key_code == VK_DELETE;
    std::array<char, kNameSize> name;
    if (key_code >= VK_F1 && key_code <= VK_F24) {
        snprintf(name.data(), name.size(), "F%d", key_code - VK_F1 + 1);
    } else if (GetKeyNameTextA(LONG(scan << kScanCodeShift) | (static_cast<LONG>(extended) << kExtendedShift),
                               name.data(), name.size()) == 0) {
        snprintf(name.data(), name.size(), "key %#x", key_code);
    }
    return name.data();
}

void HandleMessages() {
    std::vector<Message> messages;
    {
        std::lock_guard hold(g_message_lock);
        messages.swap(g_messages);
    }
    ImGuiIO& imgui_io = ImGui::GetIO();
    for (const Message& message : messages) {
        switch (message.msg) {
            case WM_KEYDOWN:
            case WM_SYSKEYDOWN: {
                int key_code = int(message.w);
                if (g_picking_key) {
                    if (UsableMenuKey(key_code)) {
                        g_settings.menu_key = key_code;
                        SettingsSave();
                    } else if (key_code != VK_ESCAPE) {
                        Notify("%s can't be the menu key.", KeyName(key_code).c_str());
                    }
                    g_picking_key = false;
                } else if (key_code == g_settings.menu_key || (key_code == VK_ESCAPE && g_open)) {
                    g_open = !g_open;
                } else if (ImGuiKey key = KeyFor(key_code)) {
                    imgui_io.AddKeyEvent(key, true);
                }
                break;
            }
            case WM_KEYUP:
            case WM_SYSKEYUP:
                if (ImGuiKey key = KeyFor(int(message.w))) { imgui_io.AddKeyEvent(key, false); }
                break;
            case WM_KILLFOCUS:
                g_picking_key = false;
                imgui_io.AddFocusEvent(false);
                break;
            case WM_MOUSEMOVE:
                imgui_io.AddMousePosEvent(float(GET_X_LPARAM(message.l)), float(GET_Y_LPARAM(message.l)));
                break;
            case WM_LBUTTONDOWN:
            case WM_LBUTTONDBLCLK:
            case WM_RBUTTONDOWN:
            case WM_RBUTTONDBLCLK:
            case WM_LBUTTONUP:
            case WM_RBUTTONUP: {
                bool right = message.msg >= WM_RBUTTONDOWN;
                bool down = message.msg != WM_LBUTTONUP && message.msg != WM_RBUTTONUP;
                imgui_io.AddMousePosEvent(float(GET_X_LPARAM(message.l)), float(GET_Y_LPARAM(message.l)));
                imgui_io.AddMouseButtonEvent(right ? 1 : 0, down);
                break;
            }
            case WM_MOUSEWHEEL:
                imgui_io.AddMouseWheelEvent(0, float(GET_WHEEL_DELTA_WPARAM(message.w)) / WHEEL_DELTA);
                break;
            default:
                break;
        }
    }
}

// ---- Notifications

struct Note {
    std::string text;
    DWORD start;
};
constexpr DWORD kNoteMs = 10000;
constexpr float kNoteAlpha = 0.8F;
std::deque<Note> g_notes;

void DrawNotes() {
    DWORD now = GetTickCount();
    while (!g_notes.empty() && now - g_notes.front().start > kNoteMs) { g_notes.pop_front(); }
    if (g_notes.empty()) { return; }
    const ImGuiViewport* view = ImGui::GetMainViewport();
    float pad = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({view->WorkPos.x + pad, view->WorkPos.y + view->WorkSize.y - pad}, 0, {0, 1});
    ImGui::SetNextWindowBgAlpha(kNoteAlpha);
    ImGui::Begin("##notes", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    for (const Note& note : g_notes) { ImGui::TextUnformatted(note.text.c_str()); }
    ImGui::End();
}

// For a while after the game started, until the player opens the menu, and never during an online match. The Menu tab
// keeps the news.
auto UpdateBannerVisible() -> bool {
    constexpr DWORD kBannerMs = 30000;
    static bool started = false;
    static bool over = false;
    static DWORD start = 0;
    if (over || OldParts().empty()) { return false; }
    if (!started) {
        started = true;
        start = GetTickCount();
    }
    over = g_open || InLobby() || GetTickCount() - start > kBannerMs;
    return !over;
}

// Tells the player when someone with the mod shares a lobby with them, and when rollback won't work.
void NoticeModUsers() {
    static uint64_t lobby = 0;
    static std::set<uint64_t> known;
    const Lobby& current = CurrentLobby();
    if (current.id != lobby) {
        known.clear();
        if (const char* why = WhyNoRollback(); current.id != 0 && why != nullptr) {
            Notify("%s", why);
        }
    }
    lobby = current.id;
    for (const LobbyPlayer& player : current.players) {
        if (player.self || !player.HasMod() || !known.insert(player.id).second) { continue; }
        const ExtensionEntry* rollback = player.mod.Find(kRollbackId);
        if (rollback == nullptr || !rollback->working) {
            Notify("%s has the Improvement Mod, but rollback doesn't work on their PC.", player.name.c_str());
        } else if (g_settings.notifications) {
            Notify(CanRollBackWith(player) || Rollback() == nullptr
                       ? "%s has the Improvement Mod."
                       : "%s has the Improvement Mod, but their version of the rollback doesn't work with yours.",
                   player.name.c_str());
        }
    }
}

// ---- The menu

constexpr ImVec4 kGood = {0.45F, 0.90F, 0.55F, 1}, kWarn = {1.00F, 0.78F, 0.35F, 1};

// Saves once the player lets go of the widget before this call, not on every step of a drag.
void SaveWhenDone() {
    if (ImGui::IsItemDeactivatedAfterEdit()) { SettingsSave(); }
}

// The menu is too narrow for a label beside its slider or list.
auto IsNarrow() -> bool {
    constexpr float kNarrow = 26;  // in font sizes
    return ImGui::GetContentRegionAvail().x < kNarrow * ImGui::GetFontSize();
}

// For a slider or a list, whose label is beside it, or above it if the menu is narrow. Returns the label for ImGui.
auto PlaceLabel(const char* label) -> std::string {
    constexpr float kRoomForLabel = 12;  // in font sizes
    if (!IsNarrow()) {
        ImGui::SetNextItemWidth(-kRoomForLabel * ImGui::GetFontSize());
        return label;
    }
    ImGui::TextWrapped("%s", label);
    ImGui::SetNextItemWidth(-1);
    return std::string("##") + label;
}

// A checkbox whose label wraps if it doesn't fit.
auto WrappedCheckbox(const char* label, bool& value) -> bool {
    const float room = ImGui::GetContentRegionAvail().x - ImGui::GetFrameHeight() - ImGui::GetStyle().ItemInnerSpacing.x;
    if (ImGui::CalcTextSize(label, nullptr, true).x <= room) { return ImGui::Checkbox(label, &value); }
    bool changed = ImGui::Checkbox((std::string("##") + label).c_str(), &value);
    ImGui::SameLine(0, ImGui::GetStyle().ItemInnerSpacing.x);
    ImGui::TextWrapped("%s", label);
    if (ImGui::IsItemClicked()) {
        value = !value;
        changed = true;
    }
    return changed;
}

void Slider(const char* label, std::atomic<int>& value, int lowest, int highest, const char* format) {
    int edited = value;
    const std::string placed = PlaceLabel(label);
    if (ImGui::SliderInt(placed.c_str(), &edited, lowest, highest, format, ImGuiSliderFlags_AlwaysClamp)) { value = edited; }
    SaveWhenDone();
}

void Checkbox(const char* label, std::atomic<bool>& value) {
    bool edited = value;
    if (!WrappedCheckbox(label, edited)) { return; }
    value = edited;
    SettingsSave();
}

// A setting that is a list of names.
void ExtensionList(SettingPlace place, const BsimSetting& setting, const BsimChoices& choices) {
    // Unsigned, because the numbers may go up to the largest int.
    const auto lowest = static_cast<uint32_t>(setting.lowest);
    const uint32_t now = static_cast<uint32_t>(ExtensionSetting(place)) - lowest;
    const std::string label = PlaceLabel(setting.label);
    if (!ImGui::BeginCombo(label.c_str(), choices.names[now], ImGuiComboFlags_HeightLargest)) {
        return;
    }
    for (uint32_t i = 0; i < choices.name_count; ++i) {
        ImGui::PushID(static_cast<int>(i));  // two may have the same name
        if (ImGui::Selectable(choices.names[i], i == now) && i != now) {
            ChangeExtensionSetting(place, static_cast<int32_t>(lowest + i));
            SaveExtensionSettings(place.extension);
        }
        if (i == now) {
            ImGui::SetItemDefaultFocus();
        }
        ImGui::PopID();
    }
    ImGui::EndCombo();
}

// The settings of an extension, in the order of its list.
void ExtensionSettings(uint32_t extension) {
    const BsimExtension* offers = ActiveExtension(extension);
    for (uint32_t i = 0; i < offers->setting_count; ++i) {
        const BsimSetting& setting = offers->settings[i];
        int value = ExtensionSetting({.extension = extension, .setting = i});
        const BsimChoices* choices = ExtensionSettingChoices({.extension = extension, .setting = i});
        if (choices != nullptr) {
            ExtensionList({.extension = extension, .setting = i}, setting, *choices);
        } else if (setting.format != nullptr) {
            const std::string label = PlaceLabel(setting.label);
            if (ImGui::SliderInt(label.c_str(), &value, setting.lowest, setting.highest, setting.format,
                                 ImGuiSliderFlags_AlwaysClamp)) {
                ChangeExtensionSetting({.extension = extension, .setting = i}, value);
            }
            // Once the player lets go, not on every step of a drag.
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                SaveExtensionSettings(extension);
            }
        } else if (bool enabled = value != 0; WrappedCheckbox(setting.label, enabled)) {
            ChangeExtensionSetting({.extension = extension, .setting = i}, enabled ? 1 : 0);
            SaveExtensionSettings(extension);
        }
        if (setting.note != nullptr) {
            ImGui::TextDisabled("%s", setting.note);
        }
        ImGui::Spacing();
    }
}

// A list of an extension. Only asks for the names of the rows that show, because there may be thousands. The last list
// of a tab gets more rows if the menu is tall enough.
void ExtensionEntries(const BsimList& list, bool last) {
    constexpr uint32_t kMostEntries = 100000;
    constexpr float kRows = 8;
    const uint32_t entries = list.count();
    const int count = entries <= kMostEntries ? static_cast<int>(entries) : 0;  // more is a mistake, like -1
    ImGui::TextUnformatted(list.label);
    if (count == 0) {
        ImGui::TextDisabled("%s", list.empty != nullptr ? list.empty : "Empty");
        return;
    }
    const float row_height = ImGui::GetTextLineHeightWithSpacing();
    const float frame = 2 * ImGui::GetStyle().FramePadding.y;
    // Below it are a space and the line with the version.
    const float room = ImGui::GetContentRegionAvail().y - frame - (2 * row_height);
    const float most_rows = last ? std::max(kRows, std::floor(room / row_height)) : kRows;
    const float height = (std::min(static_cast<float>(count), most_rows) * row_height) + frame;
    if (!ImGui::BeginListBox("##list", {-1, height})) {
        return;
    }
    const int32_t chosen = list.chosen();
    int clicked = -1;
    ImGuiListClipper clipper;
    clipper.Begin(count, row_height);
    while (clipper.Step()) {
        for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; ++i) {
            ImGui::PushID(i);
            // The name isn't the label, because ImGui leaves out what follows a ## in one.
            const float left = ImGui::GetCursorPosX();
            if (ImGui::Selectable("##entry", i == chosen)) {
                clicked = i;
            }
            const char* name = list.name(static_cast<uint32_t>(i));
            ImGui::SameLine(left);
            ImGui::TextUnformatted(name != nullptr ? name : "");
            ImGui::PopID();
        }
    }
    ImGui::EndListBox();
    if (clicked >= 0) {
        list.choose(static_cast<uint32_t>(clicked));
    }
}

void ExtensionLists(const BsimExtension& offers) {
    for (uint32_t i = 0; i < offers.list_count; ++i) {
        ImGui::PushID(static_cast<int>(i));
        ExtensionEntries(offers.lists[i], i + 1 == offers.list_count);
        ImGui::PopID();
        ImGui::Spacing();
    }
}

void NetplayTab() {
    if (const char* why = WhyNoRollback(); why != nullptr) {
        ImGui::PushStyleColor(ImGuiCol_Text, kWarn);
        ImGui::TextWrapped("%s", why);
        ImGui::PopStyleColor();
        return;
    }
    const BsimDeclaration* rollback = Rollback();
    if (rollback == nullptr) {
        return;  // not loaded yet
    }
    ImGui::TextColored(kWarn, "Online rollback is new and still being tested.");
    ImGui::TextWrapped("It is used when both fighters have a version that works with the other's. The Lobby tab shows that. "
                       "Others in the room can watch, with or without the mod.");
    ImGui::Spacing();
    ExtensionSettings(kRollbackIndex);
    ImGui::TextDisabled("Rollback %s, network version %d", StatusOf(kRollbackIndex).version.c_str(), rollback->network_version);
}

void ExtensionsTab() {
    ImGui::TextWrapped("DLLs in the bsim\\extensions folder. Only use ones from people you trust: they can do anything on your PC.");
    ImGui::Spacing();
    if (ExtensionCount() == 0) {
        ImGui::TextDisabled("There are none.");
    }
    for (uint32_t i = 0; i < ExtensionCount(); ++i) {
        const ExtensionStatus status = StatusOf(i);
        ImGui::PushID(static_cast<int>(i));
        ImGui::Separator();
        const std::string name = status.id.empty() ? status.file : status.id + " " + status.version;
        bool wanted = status.wanted;
        if (!status.has_switch) {
            ImGui::TextUnformatted(name.c_str());
        } else if (ImGui::Checkbox(name.c_str(), &wanted)) {
            SwitchExtension(i, wanted);
        }
        ImGui::SameLine();
        if (status.active) {
            ImGui::TextColored(kGood, "On");
        } else {
            ImGui::TextColored(kWarn, "%s", status.has_switch ? "Off" : "Not loaded");
        }
        if (!status.id.empty()) {
            ImGui::TextDisabled("%s", status.file.c_str());
        }
        if (!status.note.empty()) {
            ImGui::TextWrapped("%s", status.note.c_str());
        }
        ImGui::PopID();
    }
}

// Everything in a tab. It scrolls by itself, so that the names of the tabs stay in view.
template <class Draw>
void TabContents(const Draw& draw) {
    if (ImGui::BeginChild("contents", {0, 0}, ImGuiChildFlags_NavFlattened)) {
        ImGui::Spacing();
        ImGui::PushTextWrapPos(0);  // at the right edge
        draw();
        ImGui::PopTextWrapPos();
    }
    ImGui::EndChild();
}

// An arrow at one end of the tabs. Returns whether the player clicked on it or holds it down.
auto TabArrow(ImGuiDir direction, ImVec2 position) -> bool {
    ImGui::SetCursorScreenPos(position);
    ImGui::PushStyleColor(ImGuiCol_Button, 0);
    ImGui::PushItemFlag(ImGuiItemFlags_ButtonRepeat, true);
    ImGui::PushItemFlag(ImGuiItemFlags_NoNav, true);  // the arrow keys go through the tabs themselves
    const bool pressed = ImGui::ArrowButtonEx(direction == ImGuiDir_Left ? "##more left" : "##more right", direction,
                                              {ImGui::GetFrameHeight(), ImGui::GetFrameHeight()});
    ImGui::PopItemFlag();
    ImGui::PopItemFlag();
    ImGui::PopStyleColor();
    return pressed;
}

// The start of the tab that is the closest to a scroll position.
auto NearestTab(const ImGuiTabBar& tabs, float scroll) -> float {
    float nearest = 0;
    for (const ImGuiTabItem& tab : tabs.Tabs) {
        if (std::abs(tab.Offset - scroll) < std::abs(nearest - scroll)) { nearest = tab.Offset; }
    }
    return nearest;
}

// Hides tabs that would only show in part, so that every name that shows is complete.
void HideCutTabs(ImGuiTabBar& tabs) {
    // Lays out the tabs, which ImGui otherwise does in the middle of drawing the first one. It has no width of its own.
    ImGui::TabItemSpacing("##layout", ImGuiTabItemFlags_Leading, 0);
    float first = FLT_MAX;
    float last = 0;
    for (const ImGuiTabItem& tab : tabs.Tabs) {
        const float left = tabs.BarRect.Min.x + tab.Offset - tabs.ScrollingAnim;
        const float right = left + tab.Width;
        const bool whole = left >= tabs.ScrollingRectMinX - 1 && right <= tabs.ScrollingRectMaxX + 1;
        if (!whole) { continue; }
        first = std::min(first, left);
        last = std::max(last, right);
    }
    if (first > last) { return; }  // not even one fits
    tabs.ScrollingRectMinX = first;
    tabs.ScrollingRectMaxX = last;
}

// Call after BeginTabBar, before the first tab. If the tabs don't fit, they scroll with the mouse wheel and with an arrow
// at each end that has more of them. ImGui's own arrows are both on the right, always look the same, and change the tab.
void ScrollTabs() {
    constexpr float kStep = 0.6F;  // of the width that shows
    ImGuiTabBar& tabs = *ImGui::GetCurrentTabBar();
    if (tabs.WidthAllTabsIdeal <= tabs.BarRect.GetWidth()) { return; }  // as of the last frame
    const ImRect all = tabs.BarRect;
    const float arrow = ImGui::GetFrameHeight();
    tabs.BarRect.Min.x += arrow;
    tabs.BarRect.Max.x -= arrow;
    const float step = kStep * tabs.BarRect.GetWidth();
    const float end = tabs.WidthAllTabsIdeal - tabs.BarRect.GetWidth();
    const ImVec2 cursor = ImGui::GetCursorScreenPos();
    float scroll = 0;
    if (tabs.ScrollingTarget >= 1 && TabArrow(ImGuiDir_Left, all.Min)) { scroll -= step; }
    if (tabs.ScrollingTarget <= end - 1 && TabArrow(ImGuiDir_Right, {tabs.BarRect.Max.x, all.Min.y})) { scroll += step; }
    ImGui::SetCursorScreenPos(cursor);
    if (ImGui::IsWindowHovered() && ImGui::IsMouseHoveringRect(all.Min, all.Max)) {
        scroll -= (ImGui::GetIO().MouseWheel + ImGui::GetIO().MouseWheelH) * step;
    }
    if (scroll != 0) {
        tabs.ScrollingTarget = std::clamp(NearestTab(tabs, tabs.ScrollingTarget + scroll), 0.0F, end);
        tabs.ScrollingTargetDistToVisibility = 0;  // slide there instead of jumping
    }
    HideCutTabs(tabs);
}

// Each extension that is on and has settings or lists gets a tab. The rollback has the Netplay tab instead.
void TabsOfExtensions() {
    for (uint32_t i = 0; i < ExtensionCount(); ++i) {
        const BsimExtension* offers = ActiveExtension(i);
        const ExtensionStatus status = StatusOf(i);
        if (offers == nullptr || (offers->setting_count == 0 && offers->list_count == 0) || status.id == kRollbackId) {
            continue;
        }
        // Two may have the same name, so ImGui gets the id too.
        const std::string label = (offers->tab != nullptr ? offers->tab : status.id) + "###extension " + status.id;
        if (ImGui::BeginTabItem(label.c_str())) {
            TabContents([&]() -> void {
                ExtensionSettings(i);
                ExtensionLists(*offers);
                ImGui::TextDisabled("%s %s", status.id.c_str(), status.version.c_str());
            });
            ImGui::EndTabItem();
        }
    }
}

void RollbackCell(const LobbyPlayer& player) {
    const ExtensionEntry* rollback = player.mod.Find(kRollbackId);
    if (!player.HasMod()) {
        ImGui::TextDisabled("No");
    } else if (rollback == nullptr || !rollback->working) {
        ImGui::TextColored(kWarn, "Doesn't work");
    } else if (player.self || CanRollBackWith(player)) {
        ImGui::TextColored(kGood, "Yes, %s", rollback->version.c_str());
    } else {
        ImGui::TextColored(kWarn, "No match, %s", rollback->version.c_str());
    }
}

void LobbyTab() {
    const Lobby& lobby = CurrentLobby();
    if (lobby.id == 0) {
        ImGui::TextWrapped("You aren't in a lobby. Once you join or create one, this shows who has the mod.");
        return;
    }
    if (!ImGui::BeginTable("players", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) { return; }
    ImGui::TableSetupColumn("Player");
    ImGui::TableSetupColumn("Improvement Mod");
    ImGui::TableSetupColumn("Rollback");
    ImGui::TableHeadersRow();
    for (const LobbyPlayer& player : lobby.players) {
        ImGui::TableNextRow();
        ImGui::TableNextColumn();
        ImGui::TextUnformatted(player.name.c_str());
        if (player.self) {
            ImGui::SameLine();
            ImGui::TextDisabled("(you)");
        }
        ImGui::TableNextColumn();
        if (player.HasMod()) {
            ImGui::TextColored(kGood, "Yes, %s", player.mod.version.c_str());
        } else {
            ImGui::TextDisabled("No");
        }
        ImGui::TableNextColumn();
        RollbackCell(player);
    }
    ImGui::EndTable();
}

void MenuTab() {
    if (!OldParts().empty()) {
        DrawUpdateText(OldParts());
        ImGui::Separator();
    }
    ImGui::Text("Menu key: %s", KeyName(g_settings.menu_key).c_str());
    ImGui::SameLine();
    if (g_picking_key) {
        ImGui::TextColored(kWarn, "Press a key, or Escape to cancel");
    } else if (ImGui::Button("Change")) {
        g_picking_key = true;
    }
    Slider("Menu size", g_settings.menu_scale, kSmallestScale, kLargestScale, "%d%%");
    Checkbox("Tell me when a player with the mod is in my lobby", g_settings.notifications);
    Checkbox("Check for updates when the game starts", g_settings.check_updates);
    ImGui::TextDisabled("This asks GitHub for the version of the latest release. It never installs anything.");
}

#if BSR_TESTS
void TestsTab() {
    ImGui::TextWrapped("For testing the mod. Close the menu, then press these during an offline match.");
    ImGui::Spacing();
    constexpr auto kKeys = std::to_array<std::pair<const char*, const char*>>({{"F3", "GekkoNet test"},
                                                                               {"F4", "Rollback stress test"},
                                                                               {"F5", "Save the match"},
                                                                               {"F6", "Load the saved match"},
                                                                               {"F7", "Determinism test"},
                                                                               {"F8", "Memory report in the log"},
                                                                               {"F9", "Probe report in the log"}});
    for (const auto& [key, what] : kKeys) { ImGui::BulletText("%s: %s", key, what); }
}
#endif

// The settings have the menu's size for a scale of 1, so that it grows and shrinks with everything in it.
// Call before Begin. Returns whether this frame changes the size of an open menu.
auto SizeMenu(ImVec2 screen) -> bool {
    static float last_scale = 0;
    static ImVec2 last_screen;
    const float scale = ImGui::GetStyle().FontScaleMain;
    const ImVec2 smallest = {std::min(kSmallestWidth * scale, screen.x), std::min(kSmallestHeight * scale, screen.y)};
    ImGui::SetNextWindowSizeConstraints(smallest, screen);
    const bool changed = scale != last_scale || screen.x != last_screen.x || screen.y != last_screen.y;
    last_scale = scale;
    last_screen = screen;
    // Not in every other frame, or it would work against the player who resizes the menu.
    ImGui::SetNextWindowSize({static_cast<float>(g_settings.menu_width) * scale, static_cast<float>(g_settings.menu_height) * scale},
                             changed ? ImGuiCond_Always : ImGuiCond_Appearing);
    return changed;
}

// Call before End. Saves the size once the player lets go.
void RememberMenuSize(bool sized) {
    static ImVec2 last;
    static bool unsaved = false;
    const ImVec2 size = ImGui::GetWindowSize();
    if (!sized && !ImGui::IsWindowAppearing() && (size.x != last.x || size.y != last.y)) {
        const float scale = ImGui::GetStyle().FontScaleMain;
        g_settings.menu_width = std::clamp(static_cast<int>(std::lround(size.x / scale)), kSmallestWidth, kLargestWidth);
        g_settings.menu_height = std::clamp(static_cast<int>(std::lround(size.y / scale)), kSmallestHeight, kLargestHeight);
        unsaved = true;
    }
    last = size;
    if (unsaved && !ImGui::IsMouseDown(0)) {
        SettingsSave();
        unsaved = false;
    }
}

void DrawMenu() {
    const ImGuiViewport* view = ImGui::GetMainViewport();
    float font_size = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({view->WorkPos.x + (2 * font_size), view->WorkPos.y + (2 * font_size)},
                            ImGuiCond_FirstUseEver);
    const bool sized = SizeMenu(view->WorkSize);
    bool stay = true;
    std::array<char, kNameSize> title;
    snprintf(title.data(), title.size(), "Blade Strangers Improvement Mod %s###menu", kLoaderVersion);
    if (ImGui::Begin(title.data(), &stay, ImGuiWindowFlags_NoCollapse) &&
        ImGui::BeginTabBar("tabs", ImGuiTabBarFlags_FittingPolicyScroll | ImGuiTabBarFlags_NoTabListScrollingButtons)) {
        ScrollTabs();
        constexpr auto kTabs = std::to_array<std::pair<const char*, void (*)()>>({
            {"Netplay", &NetplayTab},
            {"Lobby", &LobbyTab},
            {"Extensions", &ExtensionsTab},
            {"Menu", &MenuTab},
#if BSR_TESTS
            {"Tests", &TestsTab},
#endif
        });
        for (const auto& [name, draw] : kTabs) {
            if (!ImGui::BeginTabItem(name)) { continue; }
            TabContents(draw);
            ImGui::EndTabItem();
        }
        TabsOfExtensions();
        ImGui::EndTabBar();
    }
    RememberMenuSize(sized);
    ImGui::End();
    if (!stay) { g_open = false; }
}

// ---- Setup and OpenGL

// Player names can be in any script. Glyphs are only made when they are first shown.
void AddFonts() {
    ImFontAtlas* fonts = ImGui::GetIO().Fonts;
    fonts->AddFontDefaultVector();
    std::array<wchar_t, MAX_PATH> dir;
    UINT length = GetWindowsDirectoryW(dir.data(), MAX_PATH);
    if (length == 0 || length > MAX_PATH - kFontNameRoom) { return; }
    for (const char* file : {"meiryo.ttc", "msgothic.ttc", "msyh.ttc", "simsun.ttc", "malgun.ttf", "gulim.ttc",
                             "segoeui.ttf", "arial.ttf"}) {
        std::array<char, MAX_PATH * 3> path;
        WideCharToMultiByte(CP_UTF8, 0, dir.data(), -1, path.data(), MAX_PATH * 2, nullptr, nullptr);
        std::string full = std::string(path.data()) + "\\Fonts\\" + file;
        std::array<wchar_t, MAX_PATH * 2> wide;
        MultiByteToWideChar(CP_UTF8, 0, full.c_str(), -1, wide.data(), MAX_PATH * 2);
        if (GetFileAttributesW(wide.data()) == INVALID_FILE_ATTRIBUTES) { continue; }
        ImFontConfig config;
        config.MergeMode = true;
        config.Flags |= ImFontFlags_NoLoadError;
        fonts->AddFontFromFileTTF(full.c_str(), 0, &config);
    }
}

// The menu draws in the game's own OpenGL context. A context of its own doesn't work: it was
// tried in the game (exp29), and nothing it drew was shown.
constexpr GLenum kDrawFramebuffer = 0x8CA9, kDrawFramebufferBinding = 0x8CA6, kFramebufferSrgb = 0x8DB9;
constexpr GLenum kPixelUnpackBuffer = 0x88EC, kPixelUnpackBufferBinding = 0x88EF;
constexpr GLenum kProfileMask = 0x9126, kRasterizerDiscard = 0x8C89;
using BindFn = void(WINAPI*)(GLenum, GLuint);
BindFn g_bind_framebuffer = nullptr, g_bind_buffer = nullptr;
bool g_old_style_gl = false;  // has the alpha test, which also applies to shaders
bool g_failed = false;

// The OpenGL state that can hide or garble the menu and that ImGui's renderer leaves alone.
// Set for the menu here, and put back at the end.
class GameGlState {
public:
    GameGlState() {
        if (g_bind_framebuffer != nullptr) { glGetIntegerv(kDrawFramebufferBinding, &framebuffer_); }
        if (framebuffer_ != 0) { g_bind_framebuffer(kDrawFramebuffer, 0); }
        glGetIntegerv(GL_DRAW_BUFFER, &draw_buffer_);
        if (draw_buffer_ != GL_BACK) { glDrawBuffer(GL_BACK); }
        if (g_bind_buffer != nullptr) { glGetIntegerv(kPixelUnpackBufferBinding, &unpack_buffer_); }
        if (unpack_buffer_ != 0) { g_bind_buffer(kPixelUnpackBuffer, 0); }
        for (size_t i = 0; i < kSkips.size(); ++i) {
            glGetIntegerv(kSkips[i], &skips_[i]);
            if (skips_[i] != 0) { glPixelStorei(kSkips[i], 0); }
        }
        glGetBooleanv(GL_COLOR_WRITEMASK, color_mask_.data());
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        for (size_t i = 0; i < kCaps; ++i) {
            if (kDisabled[i] == GL_ALPHA_TEST && !g_old_style_gl) { continue; }
            on_[i] = glIsEnabled(kDisabled[i]);
            if (on_[i] != 0) { glDisable(kDisabled[i]); }
        }
    }
    ~GameGlState() {
        for (size_t i = 0; i < kCaps; ++i) {
            if (on_[i] != 0) { glEnable(kDisabled[i]); }
        }
        glColorMask(color_mask_[0], color_mask_[1], color_mask_[2], color_mask_[3]);
        for (size_t i = 0; i < kSkips.size(); ++i) {
            if (skips_[i] != 0) { glPixelStorei(kSkips[i], skips_[i]); }
        }
        if (unpack_buffer_ != 0) { g_bind_buffer(kPixelUnpackBuffer, GLuint(unpack_buffer_)); }
        if (draw_buffer_ != GL_BACK) { glDrawBuffer(GLenum(draw_buffer_)); }
        if (framebuffer_ != 0) { g_bind_framebuffer(kDrawFramebuffer, GLuint(framebuffer_)); }
    }
    [[nodiscard]] auto Framebuffer() const -> int { return framebuffer_; }

private:
    static constexpr size_t kCaps = 4;
    static constexpr std::array<GLenum, 2> kSkips = {GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS};
    static constexpr std::array<GLenum, kCaps> kDisabled = {kFramebufferSrgb, GL_COLOR_LOGIC_OP, kRasterizerDiscard,
                                                            GL_ALPHA_TEST};
    GLint framebuffer_ = 0, draw_buffer_ = 0, unpack_buffer_ = 0;
    std::array<GLint, 2> skips_ = {};
    std::array<GLboolean, 4> color_mask_ = {};
    std::array<GLboolean, kCaps> on_ = {};
};

void NewImGui() {
    ImGui::SetCurrentContext(nullptr);
    ImGui::SetCurrentContext(ImGui::CreateContext());
    ImGuiIO& imgui_io = ImGui::GetIO();
    imgui_io.IniFilename = nullptr;
    imgui_io.LogFilename = nullptr;
    imgui_io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
    imgui_io.BackendFlags = ImGuiBackendFlags_HasMouseCursors;  // ImGui draws them. It needs this to resize from an edge
    AddFonts();
}

// If the game replaces its OpenGL context, the menu starts over in the new one. The old menu is
// abandoned, not shut down: its object names may now belong to objects of the game.
auto Prepare(HWND window, HGLRC game) -> bool {
    static HGLRC current = nullptr;
    static std::map<HGLRC, ImGuiContext*> menus;
    if (g_failed || window == nullptr) { return false; }
    if (game != current) {
        auto known = menus.find(game);
        if (known != menus.end()) {
            ImGui::SetCurrentContext(known->second);
        } else {
            if (menus.empty()) {
                Notify("Blade Strangers Improvement Mod %s loaded. Press %s for its menu.", kLoaderVersion,
                       KeyName(g_settings.menu_key).c_str());
            }
            NewImGui();
            if (menus.size() >= kMostContexts || !ImGui_ImplOpenGL3_Init()) {
                Log("menu: OpenGL setup failed, the menu is off");
                g_failed = true;
                g_open = false;
                return false;
            }
            menus[game] = ImGui::GetCurrentContext();
            auto find = [](const char* name) { return FunctionCast<BindFn>(wglGetProcAddress(name)); };
            g_bind_framebuffer = find("glBindFramebuffer");
            g_bind_buffer = find("glBindBuffer");
            GLint profile = 0;
            glGetIntegerv(kProfileMask, &profile);
            g_old_style_gl = (profile & 1) == 0;
            RECT client_area = {};
            GetClientRect(window, &client_area);
            Log("menu: ready, OpenGL %s, %s profile, window %ldx%ld",
                reinterpret_cast<const char*>(glGetString(GL_VERSION)), g_old_style_gl ? "old-style" : "core",
                client_area.right, client_area.bottom);
        }
        current = game;
    }
    WatchWindow(window);
    return true;
}

// From the frame about to be shown, whatever the game reads from or into.
void ReadPixel(int pixel_x, int pixel_y, std::array<uint8_t, 4>& rgba) {
    constexpr GLenum kRead = 0x8CA8;
    constexpr GLenum kReadBinding = 0x8CAA;
    constexpr GLenum kPack = 0x88EB;
    constexpr GLenum kPackBinding = 0x88ED;
    GLint read = 0;
    GLint pack = 0;
    if (g_bind_framebuffer != nullptr) { glGetIntegerv(kReadBinding, &read); }
    if (g_bind_buffer != nullptr) { glGetIntegerv(kPackBinding, &pack); }
    if (read != 0) { g_bind_framebuffer(kRead, 0); }
    if (pack != 0) { g_bind_buffer(kPack, 0); }
    glReadPixels(pixel_x, pixel_y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba.data());
    if (pack != 0) { g_bind_buffer(kPack, GLuint(pack)); }
    if (read != 0) { g_bind_framebuffer(kRead, GLuint(read)); }
}

// Once each time the menu opens: did drawing it change the picture?
void LogFirstDraw(const std::array<uint8_t, 4>& before, const GameGlState& state, const ImVec2& position,
                  float height) {
    std::array<uint8_t, 4> after = {};
    ReadPixel(int(position.x), int(height - 1 - position.y), after);
    std::array<GLint, 4> view = {};
    glGetIntegerv(GL_VIEWPORT, view.data());
    Log("menu: opened, pixel %02x%02x%02x -> %02x%02x%02x, game viewport %dx%d, game framebuffer %d, GL error %#x",
        before[0], before[1], before[2], after[0], after[1], after[2], view[2], view[3], state.Framebuffer(),
        glGetError());
}

void SetScale(float height) {
    constexpr float kDesignHeight = 1080;
    constexpr float kSmallestFactor = 0.6F;
    // At that height:
    constexpr float kFontSize = 20;
    constexpr ImVec2 kWindowPadding = {14, 12};
    constexpr ImVec2 kFramePadding = {9, 5};
    constexpr ImVec2 kItemSpacing = {9, 8};
    constexpr ImVec2 kCellPadding = {9, 5};
    constexpr float kWindowAlpha = 0.94F;
    static float applied = 0;
    static ImGuiContext* styled = nullptr;
    float scale = std::max(height / kDesignHeight, kSmallestFactor) * float(g_settings.menu_scale) / 100.0F;
    bool fresh = styled != ImGui::GetCurrentContext();
    if (!fresh && (scale == applied || ImGui::IsMouseDown(0))) {
        return;  // not under the player's hand
    }
    applied = scale;
    styled = ImGui::GetCurrentContext();
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = style.FrameRounding = style.GrabRounding = 4;
    style.FontSizeBase = kFontSize;
    style.WindowPadding = kWindowPadding;
    style.FramePadding = kFramePadding;
    style.ItemSpacing = kItemSpacing;
    style.CellPadding = kCellPadding;
    style.Colors[ImGuiCol_WindowBg].w = kWindowAlpha;
    style.Colors[ImGuiCol_PopupBg].w = 1;  // or the settings under an open list show between its names
    style.ScaleAllSizes(scale);
    style.FontScaleMain = scale;
    style.MouseCursorScale = std::max(scale, 1.0F);  // ScaleAllSizes rounds it down to 0
    style._MainScale = std::max(scale, 1.0F);        // same for the cross that closes the window
    ImGui::GetStyle() = style;
}

}  // namespace

void Notify(const char* format, ...) {
    std::array<char, kNoteSize> text;
    va_list args;
    va_start(args, format);
    vsnprintf(text.data(), text.size(), format, args);
    va_end(args);
    if (g_notes.size() >= kMostNotes) { g_notes.pop_front(); }
    g_notes.push_back({text.data(), GetTickCount()});
}

void MenuFilterKeyboard(std::span<BYTE, kKeyCount> keys) {
    // A key pressed in the menu stays hidden until it is let go. Otherwise closing the menu
    // with Escape would also press Escape in the game.
    static std::array<bool, kKeyCount> hidden = {};
    const bool open = g_open;
    const auto menu_key = size_t(g_settings.menu_key);
    for (size_t vk = 0; vk < keys.size(); ++vk) {
        bool down = (keys[vk] & kKeyDown) != 0;
        hidden[vk] = down && (open || hidden[vk] || vk == menu_key);
        if (open || hidden[vk]) { keys[vk] = 0; }
    }
}

void MenuDraw(HDC device_context) {
    constexpr float kShortestFrame = 0.0001F;
    constexpr float kLongestFrame = 0.25F;
    constexpr float kUsualFrame = 1 / 60.0F;  // seconds
    HGLRC game = wglGetCurrentContext();
    if (game == nullptr || !Prepare(WindowFromDC(device_context), game)) { return; }
    LobbyUpdate();
    NoticeModUsers();
    HandleMessages();
    if (!g_open) { g_picking_key = false; }

    static double last = 0;
    LARGE_INTEGER counter;
    LARGE_INTEGER frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    double now = double(counter.QuadPart) / double(frequency.QuadPart);
    ImGuiIO& imgui_io = ImGui::GetIO();
    imgui_io.DeltaTime = last != 0.0 ? std::clamp(float(now - last), kShortestFrame, kLongestFrame) : kUsualFrame;
    last = now;
    const bool wins = MatchWinsUpdate();
    const auto round = CurrentConnection();
    const bool update = UpdateBannerVisible();
    if (!g_open && g_notes.empty() && !RematchVisible() && !wins && !round && !update) {
        imgui_io.ClearInputKeys();
        return;  // nothing to show: leave the game's frame alone
    }
    RECT client_area;
    if (GetClientRect(g_window, &client_area) == 0 || client_area.right <= 0 || client_area.bottom <= 0) { return; }
    imgui_io.DisplaySize = {float(client_area.right), float(client_area.bottom)};
    imgui_io.MouseDrawCursor = g_open;
    SetScale(float(client_area.bottom));
    static bool was_open = false;
    const bool opened = g_open && !was_open;
    was_open = g_open;

    GameGlState state;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    if (g_open) { DrawMenu(); }
    if (wins) { MatchWinsDraw(); }
    if (round) {
        DrawConnection(ImGui::GetBackgroundDrawList(), imgui_io.DisplaySize, round->ping_ms, round->rollback_ticks);
    }
    if (update) { DrawUpdateBanner(OldParts()); }
    RematchDraw();
    DrawNotes();
    ImGui::Render();
    // A spot in the menu's title bar, right of the text's start.
    const ImVec2 spot = {3 * ImGui::GetFontSize(), 2.2F * ImGui::GetFontSize()};
    std::array<uint8_t, 4> before = {};
    if (opened) { ReadPixel(int(spot.x), int(imgui_io.DisplaySize.y - 1 - spot.y), before); }
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (opened) { LogFirstDraw(before, state, spot, imgui_io.DisplaySize.y); }
    // The game checks for OpenGL errors of its own.
    for (int i = 0; i < kMostErrors && glGetError() != 0; ++i) {}
}

}  // namespace bsr

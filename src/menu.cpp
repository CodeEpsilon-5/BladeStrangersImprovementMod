#include "menu.h"

#include <GL/gl.h>
#include <windowsx.h>

#include <backends/imgui_impl_opengl3.h>
#include <imgui.h>

#include <algorithm>
#include <atomic>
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
#include "loader_version.h"
#include "lobby.h"
#include "log.h"
#include "match_wins.h"
#include "pointer.h"
#include "rematch.h"
#include "settings.h"

namespace bsr {
namespace {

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
    if (g_messages.size() < 1000) g_messages.push_back({msg, wparam, lparam});
}

auto ToGame(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) -> LRESULT {
    return g_unicode ? CallWindowProcW(g_game_proc, window, msg, wparam, lparam) : CallWindowProcA(g_game_proc, window, msg, wparam, lparam);
}

auto CALLBACK WindowProc(HWND window, UINT msg, WPARAM wparam, LPARAM lparam) -> LRESULT {
    bool open = g_open;
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: {
            bool repeat = lparam & (1 << 30);
            if (g_picking_key && !repeat) {
                Queue(msg, wparam, lparam);
                return 0;
            }
            if (int(wparam) == g_settings.menu_key) {
                if (!repeat) Queue(msg, wparam, lparam);
                return 0;
            }
            if (!open) break;
            Queue(msg, wparam, lparam);
            if (msg == WM_SYSKEYDOWN) break;  // Alt+F4 and Alt+Enter keep working
            return 0;
        }
        case WM_KEYUP:
        case WM_SYSKEYUP:
            // The game gets these too, or a key held while the menu opened would stay down.
            Queue(msg, wparam, lparam);
            break;
        case WM_KILLFOCUS:
            Queue(msg, wparam, lparam);
            break;
        case WM_CHAR:
            if (open) return 0;
            break;
        case WM_MOUSEMOVE:
        case WM_LBUTTONUP:
        case WM_RBUTTONUP:
            if (open) Queue(msg, wparam, lparam);
            break;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
        case WM_MOUSEWHEEL:
            if (!open) break;
            Queue(msg, wparam, lparam);
            return 0;
        case WM_SETCURSOR:
            if (!open || LOWORD(lparam) != HTCLIENT) break;
            SetCursor(nullptr);  // the menu draws its own
            return TRUE;
    }
    return ToGame(window, msg, wparam, lparam);
}

void WatchWindow(HWND window) {
    if (window == g_window) return;
    g_window = window;
    g_unicode = IsWindowUnicode(window);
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
    UINT scan = MapVirtualKeyW(key_code, MAPVK_VK_TO_VSC);
    bool extended = (key_code >= VK_PRIOR && key_code <= VK_DOWN) || key_code == VK_INSERT || key_code == VK_DELETE;
    char name[64];
    if (key_code >= VK_F1 && key_code <= VK_F24) snprintf(name, sizeof(name), "F%d", key_code - VK_F1 + 1);
    else if (!GetKeyNameTextA((scan << 16) | (extended << 24), name, sizeof(name)))
        snprintf(name, sizeof(name), "key %#x", key_code);
    return name;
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
                if (ImGuiKey key = KeyFor(int(message.w))) imgui_io.AddKeyEvent(key, false);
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
        }
    }
}

// ---- Notifications

struct Note {
    std::string text;
    DWORD start;
};
constexpr DWORD kNoteMs = 10000;
std::deque<Note> g_notes;

void DrawNotes() {
    DWORD now = GetTickCount();
    while (!g_notes.empty() && now - g_notes.front().start > kNoteMs) g_notes.pop_front();
    if (g_notes.empty()) return;
    const ImGuiViewport* view = ImGui::GetMainViewport();
    float pad = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({view->WorkPos.x + pad, view->WorkPos.y + view->WorkSize.y - pad}, 0, {0, 1});
    ImGui::SetNextWindowBgAlpha(0.8f);
    ImGui::Begin("##notes", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    for (const Note& note : g_notes) ImGui::TextUnformatted(note.text.c_str());
    ImGui::End();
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
        if (player.self || !player.HasMod() || !known.insert(player.id).second) continue;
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

const ImVec4 kGood = {0.45f, 0.90f, 0.55f, 1}, kWarn = {1.00f, 0.78f, 0.35f, 1};

// Saves once the player lets go of the widget before this call, not on every step of a drag.
void SaveWhenDone() {
    if (ImGui::IsItemDeactivatedAfterEdit()) SettingsSave();
}

void Slider(const char* label, std::atomic<int>& value, int lowest, int highest, const char* format) {
    int edited = value;
    if (ImGui::SliderInt(label, &edited, lowest, highest, format, ImGuiSliderFlags_AlwaysClamp)) value = edited;
    SaveWhenDone();
}

void Checkbox(const char* label, std::atomic<bool>& value) {
    bool edited = value;
    if (!ImGui::Checkbox(label, &edited)) return;
    value = edited;
    SettingsSave();
}

// The settings of an extension, in the order of its list.
void ExtensionSettings(const BsimExtension& extension) {
    for (uint32_t i = 0; i < extension.setting_count; ++i) {
        const BsimSetting& setting = extension.settings[i];
        int value = ExtensionSetting(i);
        if (setting.format != nullptr) {
            if (ImGui::SliderInt(setting.label, &value, setting.lowest, setting.highest, setting.format, ImGuiSliderFlags_AlwaysClamp)) {
                ChangeExtensionSetting(i, value);
            }
            // Once the player lets go, not on every step of a drag.
            if (ImGui::IsItemDeactivatedAfterEdit()) {
                SaveExtensionSettings();
            }
        } else if (bool enabled = value != 0; ImGui::Checkbox(setting.label, &enabled)) {
            ChangeExtensionSetting(i, enabled ? 1 : 0);
            SaveExtensionSettings();
        }
        if (setting.note != nullptr) {
            ImGui::TextDisabled("%s", setting.note);
        }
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
    const BsimExtension* rollback = Rollback();
    if (rollback == nullptr) {
        return;  // not loaded yet
    }
    ImGui::TextColored(kWarn, "Online rollback is new and still being tested.");
    ImGui::TextWrapped("It is used when both fighters have a version that works with the other's. The Lobby tab shows that. "
                       "Others in the room can watch, with or without the mod.");
    ImGui::Spacing();
    ExtensionSettings(*rollback);
    ImGui::TextDisabled("Rollback %s, network version %d", rollback->version, rollback->network_version);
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
    if (!lobby.id) {
        ImGui::TextWrapped("You aren't in a lobby. Once you join or create one, this shows who has the mod.");
        return;
    }
    if (!ImGui::BeginTable("players", 3, ImGuiTableFlags_RowBg | ImGuiTableFlags_BordersInnerH)) return;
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
    ImGui::Text("Menu key: %s", KeyName(g_settings.menu_key).c_str());
    ImGui::SameLine();
    if (g_picking_key) ImGui::TextColored(kWarn, "Press a key, or Escape to cancel");
    else if (ImGui::Button("Change")) g_picking_key = true;
    Slider("Menu size", g_settings.menu_scale, 75, 200, "%d%%");
    Checkbox("Tell me when a player with the mod is in my lobby", g_settings.notifications);
}

#if BSR_TESTS
void TestsTab() {
    ImGui::TextWrapped("For testing the mod. Close the menu, then press these during an offline match.");
    ImGui::Spacing();
    constexpr const char* kKeys[][2] = {{"F3", "GekkoNet test"},      {"F4", "Rollback stress test"},
                                        {"F5", "Save the match"},     {"F6", "Load the saved match"},
                                        {"F7", "Determinism test"},   {"F8", "Memory report in the log"},
                                        {"F9", "Probe report in the log"}};
    for (auto& [key, what] : kKeys) ImGui::BulletText("%s: %s", key, what);
}
#endif

void DrawMenu() {
    const ImGuiViewport* view = ImGui::GetMainViewport();
    float font_size = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({view->WorkPos.x + 2 * font_size, view->WorkPos.y + 2 * font_size}, ImGuiCond_FirstUseEver);
    ImGui::SetNextWindowSize({std::min(34 * font_size, view->WorkSize.x), std::min(23 * font_size, view->WorkSize.y)});
    bool stay = true;
    char title[64];
    snprintf(title, sizeof(title), "Blade Strangers Improvement Mod %s###menu", kLoaderVersion);
    if (ImGui::Begin(title, &stay, ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize) &&
        ImGui::BeginTabBar("tabs")) {
        constexpr std::pair<const char*, void (*)()> kTabs[] = {
            {"Netplay", &NetplayTab}, {"Lobby", &LobbyTab}, {"Menu", &MenuTab},
#if BSR_TESTS
            {"Tests", &TestsTab},
#endif
        };
        for (auto& [name, draw] : kTabs) {
            if (!ImGui::BeginTabItem(name)) continue;
            ImGui::Spacing();
            ImGui::PushItemWidth(-12 * font_size);
            draw();
            ImGui::PopItemWidth();
            ImGui::EndTabItem();
        }
        ImGui::EndTabBar();
    }
    ImGui::End();
    if (!stay) g_open = false;
}

// ---- Setup and OpenGL

// Player names can be in any script. Glyphs are only made when they are first shown.
void AddFonts() {
    ImFontAtlas* fonts = ImGui::GetIO().Fonts;
    fonts->AddFontDefaultVector();
    wchar_t dir[MAX_PATH];
    UINT length = GetWindowsDirectoryW(dir, MAX_PATH);
    if (!length || length > MAX_PATH - 32) return;
    for (const char* file : {"meiryo.ttc", "msgothic.ttc", "msyh.ttc", "simsun.ttc", "malgun.ttf", "gulim.ttc",
                             "segoeui.ttf", "arial.ttf"}) {
        char path[MAX_PATH * 3];
        WideCharToMultiByte(CP_UTF8, 0, dir, -1, path, MAX_PATH * 2, nullptr, nullptr);
        std::string full = std::string(path) + "\\Fonts\\" + file;
        wchar_t wide[MAX_PATH * 2];
        MultiByteToWideChar(CP_UTF8, 0, full.c_str(), -1, wide, MAX_PATH * 2);
        if (GetFileAttributesW(wide) == INVALID_FILE_ATTRIBUTES) continue;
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
        if (g_bind_framebuffer) glGetIntegerv(kDrawFramebufferBinding, &framebuffer_);
        if (framebuffer_) g_bind_framebuffer(kDrawFramebuffer, 0);
        glGetIntegerv(GL_DRAW_BUFFER, &draw_buffer_);
        if (draw_buffer_ != GL_BACK) glDrawBuffer(GL_BACK);
        if (g_bind_buffer) glGetIntegerv(kPixelUnpackBufferBinding, &unpack_buffer_);
        if (unpack_buffer_) g_bind_buffer(kPixelUnpackBuffer, 0);
        for (int i = 0; i < 2; ++i) {
            glGetIntegerv(kSkips[i], &skips_[i]);
            if (skips_[i]) glPixelStorei(kSkips[i], 0);
        }
        glGetBooleanv(GL_COLOR_WRITEMASK, color_mask_);
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
        for (int i = 0; i < kCaps; ++i) {
            if (kDisabled[i] == GL_ALPHA_TEST && !g_old_style_gl) continue;
            on_[i] = glIsEnabled(kDisabled[i]);
            if (on_[i]) glDisable(kDisabled[i]);
        }
    }
    ~GameGlState() {
        for (int i = 0; i < kCaps; ++i)
            if (on_[i]) glEnable(kDisabled[i]);
        glColorMask(color_mask_[0], color_mask_[1], color_mask_[2], color_mask_[3]);
        for (int i = 0; i < 2; ++i)
            if (skips_[i]) glPixelStorei(kSkips[i], skips_[i]);
        if (unpack_buffer_) g_bind_buffer(kPixelUnpackBuffer, unpack_buffer_);
        if (draw_buffer_ != GL_BACK) glDrawBuffer(draw_buffer_);
        if (framebuffer_) g_bind_framebuffer(kDrawFramebuffer, framebuffer_);
    }
    auto Framebuffer() const -> int { return framebuffer_; }

private:
    static constexpr GLenum kSkips[] = {GL_UNPACK_SKIP_PIXELS, GL_UNPACK_SKIP_ROWS};
    static constexpr GLenum kDisabled[] = {kFramebufferSrgb, GL_COLOR_LOGIC_OP, kRasterizerDiscard, GL_ALPHA_TEST};
    static constexpr int kCaps = 4;
    GLint framebuffer_ = 0, draw_buffer_ = 0, unpack_buffer_ = 0, skips_[2] = {};
    GLboolean color_mask_[4] = {}, on_[kCaps] = {};
};

void NewImGui() {
    ImGui::SetCurrentContext(nullptr);
    ImGui::SetCurrentContext(ImGui::CreateContext());
    ImGuiIO& imgui_io = ImGui::GetIO();
    imgui_io.IniFilename = nullptr;
    imgui_io.LogFilename = nullptr;
    imgui_io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NoMouseCursorChange;
    AddFonts();
}

// If the game replaces its OpenGL context, the menu starts over in the new one. The old menu is
// abandoned, not shut down: its object names may now belong to objects of the game.
auto Prepare(HWND window, HGLRC game) -> bool {
    static HGLRC current = nullptr;
    static std::map<HGLRC, ImGuiContext*> menus;
    if (g_failed || !window) return false;
    if (game != current) {
        auto known = menus.find(game);
        if (known != menus.end()) {
            ImGui::SetCurrentContext(known->second);
        } else {
            if (menus.empty())
                Notify("Blade Strangers Improvement Mod %s loaded. Press %s for its menu.", kLoaderVersion,
                       KeyName(g_settings.menu_key).c_str());
            NewImGui();
            if (menus.size() >= 20 || !ImGui_ImplOpenGL3_Init()) {
                Log("menu: OpenGL setup failed, the menu is off");
                g_failed = true;
                g_open = false;
                return false;
            }
            menus[game] = ImGui::GetCurrentContext();
            auto find = [](const char* name) {
                return reinterpret_cast<BindFn>(reinterpret_cast<void*>(wglGetProcAddress(name)));
            };
            g_bind_framebuffer = find("glBindFramebuffer");
            g_bind_buffer = find("glBindBuffer");
            GLint profile = 0;
            glGetIntegerv(kProfileMask, &profile);
            g_old_style_gl = !(profile & 1);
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
void ReadPixel(int pixel_x, int pixel_y, uint8_t (&rgba)[4]) {
    constexpr GLenum kRead = 0x8CA8, kReadBinding = 0x8CAA, kPack = 0x88EB, kPackBinding = 0x88ED;
    GLint read = 0, pack = 0;
    if (g_bind_framebuffer) glGetIntegerv(kReadBinding, &read);
    if (g_bind_buffer) glGetIntegerv(kPackBinding, &pack);
    if (read) g_bind_framebuffer(kRead, 0);
    if (pack) g_bind_buffer(kPack, 0);
    glReadPixels(pixel_x, pixel_y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
    if (pack) g_bind_buffer(kPack, pack);
    if (read) g_bind_framebuffer(kRead, read);
}

// Once each time the menu opens: did drawing it change the picture?
void LogFirstDraw(const uint8_t (&before)[4], const GameGlState& state, const ImVec2& position, float height) {
    uint8_t after[4] = {};
    ReadPixel(int(position.x), int(height - 1 - position.y), after);
    GLint view[4] = {};
    glGetIntegerv(GL_VIEWPORT, view);
    Log("menu: opened, pixel %02x%02x%02x -> %02x%02x%02x, game viewport %dx%d, game framebuffer %d, GL error %#x",
        before[0], before[1], before[2], after[0], after[1], after[2], view[2], view[3], state.Framebuffer(),
        glGetError());
}

void SetScale(float height) {
    static float applied = 0;
    static ImGuiContext* styled = nullptr;
    float scale = std::max(height / 1080.0f, 0.6f) * float(g_settings.menu_scale) / 100.0f;
    bool fresh = styled != ImGui::GetCurrentContext();
    if (!fresh && (scale == applied || ImGui::IsMouseDown(0))) return;  // not under the player's hand
    applied = scale;
    styled = ImGui::GetCurrentContext();
    ImGuiStyle style;
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = style.FrameRounding = style.GrabRounding = 4;
    style.FontSizeBase = 20;
    style.WindowPadding = {14, 12};
    style.FramePadding = {9, 5};
    style.ItemSpacing = {9, 8};
    style.CellPadding = {9, 5};
    style.Colors[ImGuiCol_WindowBg].w = 0.94f;
    style.ScaleAllSizes(scale);
    style.FontScaleMain = scale;
    style.MouseCursorScale = std::max(scale, 1.0f);  // ScaleAllSizes rounds it down to 0
    style._MainScale = std::max(scale, 1.0f);        // same for the cross that closes the window
    ImGui::GetStyle() = style;
}

}  // namespace

void Notify(const char* format, ...) {
    char text[256];
    va_list args;
    va_start(args, format);
    vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    if (g_notes.size() >= 6) g_notes.pop_front();
    g_notes.push_back({text, GetTickCount()});
}

void MenuFilterKeyboard(BYTE keys[256]) {
    // A key pressed in the menu stays hidden until it is let go. Otherwise closing the menu
    // with Escape would also press Escape in the game.
    static bool hidden[256] = {};
    const bool open = g_open;
    for (int vk = 0; vk < 256; ++vk) {
        bool down = keys[vk] & 0x80;
        hidden[vk] = down && (open || hidden[vk] || vk == g_settings.menu_key);
        if (open || hidden[vk]) keys[vk] = 0;
    }
}

void MenuDraw(HDC device_context) {
    HGLRC game = wglGetCurrentContext();
    if (!game || !Prepare(WindowFromDC(device_context), game)) return;
    LobbyUpdate();
    NoticeModUsers();
    HandleMessages();
    if (!g_open) g_picking_key = false;

    static double last = 0;
    LARGE_INTEGER counter, frequency;
    QueryPerformanceCounter(&counter);
    QueryPerformanceFrequency(&frequency);
    double now = double(counter.QuadPart) / double(frequency.QuadPart);
    ImGuiIO& imgui_io = ImGui::GetIO();
    imgui_io.DeltaTime = last ? std::clamp(float(now - last), 0.0001f, 0.25f) : 1 / 60.0f;
    last = now;
    const bool wins = MatchWinsUpdate();
    const auto round = CurrentConnection();
    if (!g_open && g_notes.empty() && !RematchVisible() && !wins && !round) {
        imgui_io.ClearInputKeys();
        return;  // nothing to show: leave the game's frame alone
    }
    RECT client_area;
    if (!GetClientRect(g_window, &client_area) || client_area.right <= 0 || client_area.bottom <= 0) return;
    imgui_io.DisplaySize = {float(client_area.right), float(client_area.bottom)};
    imgui_io.MouseDrawCursor = g_open;
    SetScale(float(client_area.bottom));
    static bool was_open = false;
    const bool opened = g_open && !was_open;
    was_open = g_open;

    GameGlState state;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    if (g_open) DrawMenu();
    if (wins) MatchWinsDraw();
    if (round) DrawConnection(ImGui::GetBackgroundDrawList(), imgui_io.DisplaySize, round->ping_ms, round->rollback_ticks);
    RematchDraw();
    DrawNotes();
    ImGui::Render();
    // A spot in the menu's title bar, right of the text's start.
    const ImVec2 spot = {3 * ImGui::GetFontSize(), 2.2f * ImGui::GetFontSize()};
    uint8_t before[4] = {};
    if (opened) ReadPixel(int(spot.x), int(imgui_io.DisplaySize.y - 1 - spot.y), before);
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
    if (opened) LogFirstDraw(before, state, spot, imgui_io.DisplaySize.y);
    // The game checks for OpenGL errors of its own.
    for (int i = 0; i < 10 && glGetError(); ++i) {}
}

}  // namespace bsr

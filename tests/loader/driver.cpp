// Runs both DLLs of the mod in the order the game does, in a stand-in for the game (make_host.py): early
// start, heaps, ticks, frames with the menu, and a lobby with other players. Of the game's code, only the loading of
// hitboxes runs, in the case "loading".
// The case is in the environment variable CASE; loader_test.sh sets up the files for it.
#include <windows.h>

#include <GL/gl.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>

#include "../../src/shared/addresses.h"
#include "menu_functions.h"  // where they are in winmm.dll, from loader_test.sh

namespace addr = bsr::addr;

namespace {

int g_failed = 0;
#define CHECK(x) \
    do { if (!(x)) { printf("  line %d: %s is wrong\n", __LINE__, #x); ++g_failed; } } while (0)

uintptr_t Game(uint32_t rva) { return reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)) + rva; }
template <class T>
T& At(uintptr_t address) { return *reinterpret_cast<T*>(address); }

int g_ticks = 0;
void* g_tick_app = nullptr;
void __fastcall GameTick(void* app, void*) {
    ++g_ticks;
    g_tick_app = app;
}

void Jump(uint32_t rva, void* target) {
    auto* code = reinterpret_cast<uint8_t*>(Game(rva));
    DWORD old;
    VirtualProtect(code, 16, PAGE_EXECUTE_READWRITE, &old);
    code[0] = 0xE9;
    *reinterpret_cast<uint32_t*>(code + 1) = uint32_t(reinterpret_cast<uintptr_t>(target)) - uint32_t(uintptr_t(code)) - 5;
    memset(code + 5, 0xCC, 11);
}

std::string ReadAll(const char* name) {
    std::string text;
    if (FILE* file = fopen(name, "rb")) {
        char part[4096];
        while (size_t n = fread(part, 1, sizeof(part), file)) text.append(part, n);
        fclose(file);
    }
    return text;
}
bool Logged(const char* what) { return ReadAll("bsrollback.log").find(what) != std::string::npos; }

int Count(const char* what) {
    const std::string log = ReadAll("bsrollback.log");
    int count = 0;
    for (size_t at = 0; (at = log.find(what, at)) != std::string::npos; ++at) ++count;
    return count;
}

bool InOrder(std::initializer_list<const char*> lines) {
    const std::string log = ReadAll("bsrollback.log");
    size_t at = 0;
    for (const char* line : lines) {
        at = log.find(line, at);
        if (at == std::string::npos) return printf("  \"%s\" is missing or too early\n", line), false;
    }
    return true;
}

HDC g_dc;
int g_width = 1280, g_height = 720;
std::string g_picture;  // where to save the next frame

// In place of the system's function in the game's imports, so the mod calls it with the menu drawn.
BOOL WINAPI Shown(HDC dc) {
    if (!g_picture.empty()) {
        std::string pixels(size_t(g_width * g_height * 3), '\0');
        glPixelStorei(GL_PACK_ALIGNMENT, 1);
        glReadPixels(0, 0, g_width, g_height, GL_RGB, GL_UNSIGNED_BYTE, pixels.data());
        FILE* file = fopen(g_picture.c_str(), "wb");
        fprintf(file, "P6 %d %d 255\n", g_width, g_height);
        for (int y = g_height; y--;) fwrite(&pixels[size_t(y * g_width * 3)], 1, size_t(g_width * 3), file);
        fclose(file);
        g_picture.clear();
    }
    return SwapBuffers(dc);
}

// What the menu showed in the last frame, by name, so that the test doesn't depend on the order or the size of anything.
// The menu calls ImGui's functions in winmm.dll for each part. The driver is in between, and asks ImGui where the part is.
struct MenuPart {
    std::string label;
    bool tab, result;  // the result of an open tab is true
    bool visible;      // not if it is scrolled away
    int x, y;          // where to click
};
std::vector<MenuPart> g_menu;
std::string g_open_tab;  // the label of one to open in the next frame

// What a label shows: ImGui leaves out a ## and what follows. One that is all hidden stays as it is.
auto VisibleLabel(const std::string& label) -> std::string {
    const size_t hidden = label.find("##");
    return hidden == 0 ? label : label.substr(0, hidden);
}

struct Point {
    float x, y;
};
template <class T>
auto MenuFunction(uint32_t rva) -> T {
    return reinterpret_cast<T>(reinterpret_cast<uintptr_t>(GetModuleHandleW(L"winmm.dll")) + rva);
}

enum class Part { kTab, kWhole, kBesideLabel };  // kBesideLabel: a slider or a list, which ends where its label starts

template <uint32_t kFunction, Part kPart, class... Rest>
class WatchedPart {
public:
    static void Start() {
        auto* code = MenuFunction<uint8_t*>(kFunction);
        DWORD old;
        VirtualProtect(code, sizeof(g_original), PAGE_EXECUTE_READWRITE, &old);
        memcpy(g_original, code, sizeof(g_original));
        Watch();
    }

private:
    using Function = bool(__cdecl*)(const char*, Rest...);
    static inline uint8_t g_original[5];

    static void Watch() {
        auto* code = MenuFunction<uint8_t*>(kFunction);
        const uint32_t distance = uint32_t(reinterpret_cast<uintptr_t>(&Called)) - uint32_t(uintptr_t(code)) - 5;
        code[0] = 0xE9;
        memcpy(code + 1, &distance, sizeof(distance));
    }
    static void OpenIfAsked(const char* label, bool*, int& flags) {
        constexpr int kSetSelected = 1 << 1;  // ImGuiTabItemFlags_SetSelected
        if (VisibleLabel(label) == g_open_tab) flags |= kSetSelected;
    }
    static auto __cdecl Called(const char* label, Rest... rest) -> bool {
        if constexpr (kPart == Part::kTab) OpenIfAsked(label, rest...);
        memcpy(MenuFunction<uint8_t*>(kFunction), g_original, sizeof(g_original));
        const bool result = MenuFunction<Function>(kFunction)(label, rest...);
        Watch();
        // The last part is now in the window of an open list, so ImGui doesn't say where the list itself is.
        if (kFunction == menu::kList && result) return result;
        const auto from = MenuFunction<Point(__cdecl*)()>(menu::kPartStart)(), to = MenuFunction<Point(__cdecl*)()>(menu::kPartEnd)();
        const float width = kPart == Part::kBesideLabel ? MenuFunction<float(__cdecl*)()>(menu::kWidthBesideLabel)() : to.x - from.x;
        const bool visible = MenuFunction<bool(__cdecl*)()>(menu::kPartVisible)();
        g_menu.push_back({label, kPart == Part::kTab, result, visible, int(from.x + width / 2), int((from.y + to.y) / 2)});
        return result;
    }
};

void WatchMenu() {
    WatchedPart<menu::kTab, Part::kTab, bool*, int>::Start();
    WatchedPart<menu::kCheckbox, Part::kWhole, bool*>::Start();
    WatchedPart<menu::kEntry, Part::kWhole, bool, int, const void*>::Start();
    WatchedPart<menu::kSlider, Part::kBesideLabel, int*, int, int, const char*, int>::Start();
    WatchedPart<menu::kList, Part::kBesideLabel, const char*, int>::Start();
}

// If there are more parts with the same label, `index` says which.
auto FindPart(const std::string& label, bool tab, int index = 0) -> const MenuPart* {
    for (const MenuPart& part : g_menu)
        if (part.tab == tab && VisibleLabel(part.label) == label && index-- == 0) return &part;
    printf("  \"%s\" is not in the menu, which has:", label.c_str());
    for (const MenuPart& part : g_menu) printf(" \"%s\"", part.label.c_str());
    puts("");
    ++g_failed;
    return nullptr;
}

void Frames(int n) {
    for (int i = 0; i < n; ++i) {
        g_menu.clear();
        MSG msg;
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
        glClearColor(0.1f, 0.2f, 0.4f, 1);
        glClear(GL_COLOR_BUFFER_BIT);
        At<decltype(&SwapBuffers)>(Game(addr::kIatSwapBuffers))(g_dc);
        Sleep(10);
    }
}

void Picture(const std::string& name) {
    g_picture = name;
    Frames(1);
}

HWND Window() {
    WNDCLASSW cls = {};
    cls.lpfnWndProc = DefWindowProcW;
    cls.lpszClassName = L"game";
    cls.style = CS_OWNDC;
    RegisterClassW(&cls);
    HWND window = CreateWindowW(L"game", L"game", WS_POPUP | WS_VISIBLE, 0, 0, g_width, g_height, nullptr, nullptr, nullptr, nullptr);
    g_dc = GetDC(window);
    PIXELFORMATDESCRIPTOR format = {sizeof(format), 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32};
    SetPixelFormat(g_dc, ChoosePixelFormat(g_dc, &format), &format);
    HGLRC gl = wglCreateContext(g_dc);
    if (!gl || !wglMakeCurrent(g_dc, gl)) return nullptr;
    return window;
}

// The game's two windows for bsim_display.dll: one with a frame, and the one that it draws in, inside the first.
HWND g_outer;
uint8_t g_display[0x100];
LRESULT CALLBACK OuterMessage(HWND window, UINT message, WPARAM wide, LPARAM param) {
    if (message == WM_SIZE && wide != SIZE_MINIMIZED) {
        g_width = LOWORD(param);
        g_height = HIWORD(param);
        if (HWND inner = GetWindow(window, GW_CHILD)) MoveWindow(inner, 0, 0, g_width, g_height, FALSE);
    }
    return DefWindowProcW(window, message, wide, param);
}
void PutInFrame(HWND inner) {
    WNDCLASSW cls = {};
    cls.lpfnWndProc = OuterMessage;
    cls.lpszClassName = L"outer";
    RegisterClassW(&cls);
    RECT size = {0, 0, g_width, g_height};
    AdjustWindowRect(&size, WS_OVERLAPPEDWINDOW, FALSE);
    g_outer = CreateWindowW(L"outer", L"outer", WS_OVERLAPPEDWINDOW | WS_VISIBLE, 40, 30, size.right - size.left, size.bottom - size.top,
                            nullptr, nullptr, nullptr, nullptr);
    SetWindowLongW(inner, GWL_STYLE, WS_CHILD | WS_VISIBLE);
    SetParent(inner, g_outer);
    static uint8_t app[0x1000], object[0x10];
    const auto address = [](const void* at) { return uint32_t(reinterpret_cast<uintptr_t>(at)); };
    At<HWND>(uintptr_t(object) + addr::kWindowHandle) = g_outer;
    At<uint32_t>(uintptr_t(app) + addr::kAppDisplay) = address(g_display);
    At<uint32_t>(Game(addr::kOuterWindowPtr)) = address(object);
    At<uint32_t>(Game(addr::kGameAppPtr)) = address(app);
}

void Click(HWND window, int x, int y) {
    PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
    Frames(3);
    PostMessageW(window, WM_LBUTTONDOWN, 0, MAKELPARAM(x, y));
    Frames(3);
    PostMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    Frames(5);
}
void Click(HWND window, const std::string& label, int index = 0) {
    Frames(2);  // the last tick may have changed the menu
    const MenuPart* part = FindPart(label, false, index);
    if (!part) return;
    if (part->visible) return Click(window, part->x, part->y);
    printf("  \"%s\" is out of view\n", label.c_str());
    ++g_failed;
}
// Not with a click, because the menu may have more tabs than fit. ImGui scrolls to the open one.
void OpenTab(const std::string& label) {
    g_open_tab = label;
    Frames(1);
    g_open_tab.clear();
    Frames(3);
    const MenuPart* tab = FindPart(label, true);
    if (!tab || tab->result) return;
    printf("  the tab \"%s\" did not open\n", label.c_str());
    ++g_failed;
}

uint32_t __fastcall PlayerDevice(uint32_t player) { return player; }
uint32_t Device(uint32_t function = addr::kPlayerDevice) { return reinterpret_cast<decltype(&PlayerDevice)>(Game(function))(5); }
UINT Saved(const char* id) { return GetPrivateProfileIntA("extensions", id, 99, ".\\bsrollback.ini"); }

// Reads the message box about the rollback and closes it, as the player would. The start waits for that.
std::string g_warning;
DWORD WINAPI CloseWarning(void*) {
    for (int i = 0; i < 1000; ++i, Sleep(10)) {
        HWND box = FindWindowA("#32770", "Blade Strangers Improvement Mod");
        if (!box) continue;
        Sleep(200);  // until its text is there
        for (HWND part = nullptr; (part = FindWindowExA(box, part, "Static", nullptr));) {
            char text[2000] = "";
            GetWindowTextA(part, text, sizeof(text));
            g_warning += text;
        }
        PostMessageW(box, WM_COMMAND, IDOK, 0);
        return 0;
    }
    return 0;
}

void Tick() {
    alignas(16) static uint8_t app[0x10000];
    reinterpret_cast<void(__fastcall*)(void*, void*)>(Game(addr::kAppTick))(app, nullptr);
}

// Has an extension save or load at the next tick. The numbers are in test_extension.cpp and BsimSaveResult.
enum { kSave = 1, kLoad = 2, kSaveAfterTick = 3, kSaveSlot = 100, kLoadSlot = 200 };
enum { kDone, kNoRollback, kOnline, kNoMatch, kNoSave, kNotNow, kNoSlot, kNoRoom };
int Ask(int request, const wchar_t* extension = L"trainer.dll") {
    HMODULE dll = GetModuleHandleW(extension);
    reinterpret_cast<void (*)(int)>(reinterpret_cast<void*>(GetProcAddress(dll, "TestAsk")))(request);
    Tick();
    return reinterpret_cast<int (*)()>(reinterpret_cast<void*>(GetProcAddress(dll, "TestResult")))();
}

// The slots of two extensions, next to the save that they share.
void Slots(uint32_t& number, uint32_t& round) {
    const wchar_t* const other = L"Alpha.dll";
    const auto save = [&](uint32_t value, int request, const wchar_t* extension = L"trainer.dll") {
        number = value;
        return Ask(request, extension) == kDone;
    };
    const auto load = [&](uint32_t value, int request, const wchar_t* extension = L"trainer.dll") {
        number = 99;
        return Ask(request, extension) == kDone && number == value;
    };
    ++round;
    Tick();
    CHECK(Ask(kLoadSlot) == kNoSave && Ask(kSaveSlot + 8) == kNoSlot && Ask(kLoadSlot + 8) == kNoSlot);
    CHECK(save(10, kSaveSlot) && save(11, kSaveSlot + 1) && save(12, kSave) && save(13, kSaveSlot + 7));
    CHECK(save(14, kSaveSlot + 1, other));
    CHECK(Ask(kLoadSlot, other) == kNoSave);  // not the slot 0 of trainer.dll
    // Each one again and again, from the newest to the oldest. A load drops what is newer.
    for (int i = 0; i < 2; ++i) CHECK(load(14, kLoadSlot + 1, other));
    for (int i = 0; i < 2; ++i) CHECK(load(13, kLoadSlot + 7));
    CHECK(Ask(kLoadSlot + 1, other) == kNoSave);
    CHECK(load(12, kLoad, other) && load(11, kLoadSlot + 1) && Ask(kLoad) == kNoSave && Ask(kLoadSlot + 7) == kNoSave);
    CHECK(load(10, kLoadSlot) && Ask(kLoadSlot + 1) == kNoSave);
    // Overwritten: in the middle, the oldest and the newest. The others stay.
    CHECK(save(20, kSaveSlot + 1) && save(21, kSaveSlot + 2) && save(22, kSaveSlot + 3));
    CHECK(save(23, kSaveSlot + 1) && save(24, kSaveSlot) && save(25, kSaveSlot) && save(26, kSaveSlot + 2));
    CHECK(load(26, kLoadSlot + 2) && load(25, kLoadSlot) && load(23, kLoadSlot + 1) && load(22, kLoadSlot + 3));
    CHECK(Ask(kLoadSlot + 1) == kNoSave);
    // One old slot, and many saves in the others after it.
    for (uint32_t i = 0; i < 200; ++i) CHECK(save(1000 + i, kSaveSlot + 4 + int(i % 4)));
    CHECK(load(1199, kLoadSlot + 7) && load(1197, kLoadSlot + 5) && load(22, kLoadSlot + 3));
    CHECK(save(30, kSaveSlot, other) && save(31, kSave));
    ++round;
    Tick();
    CHECK(Ask(kLoadSlot + 3) == kNoSave && Ask(kLoadSlot, other) == kNoSave && Ask(kLoad) == kNoSave);
    CHECK(save(32, kSaveSlot + 3) && load(32, kLoadSlot + 3));
}

// Saves and loads a match of the stand-in, which is only a number in the game's global variables.
void Saving() {
    for (const uint32_t lock : {addr::kRefCountLock, addr::kSoundDataLock})
        InitializeCriticalSection(&At<CRITICAL_SECTION>(Game(lock)));
    static uint8_t battle[0x8000];
    auto& game_battle = At<uint32_t>(Game(addr::kBattleModePtr));
    auto& number = At<uint32_t>(Game(addr::kRngB));
    CHECK(Ask(kSave) == kNoMatch && Ask(kLoad) == kNoSave);
    game_battle = uint32_t(reinterpret_cast<uintptr_t>(battle));
    CHECK(Ask(kSave) == kNoMatch);  // still loading
    At<uint32_t>(uintptr_t(battle) + addr::kBattleState) = 0x11;
    CHECK(Ask(kLoad) == kNoSave);
    CHECK(Ask(kSaveAfterTick) == kNotNow);
    number = 1234;
    CHECK(Ask(kSave) == kDone);
    for (int i = 0; i < 2; ++i) {  // more than once
        number = 99;
        Tick();
        CHECK(number == 99);
        CHECK(Ask(kLoad) == kDone && number == 1234);
    }
    At<uint32_t>(uintptr_t(battle) + addr::kBattleRound) = 1;  // the next round
    Tick();
    CHECK(Ask(kLoad) == kNoSave);
    CHECK(Ask(kSave) == kDone && Ask(kLoad) == kDone);
    Slots(number, At<uint32_t>(uintptr_t(battle) + addr::kBattleRound));
}

// The window as the next tick leaves it.
struct Place {
    int left, top, width, height;
    bool frame;
    bool operator==(const Place&) const = default;
};
Place PlaceNow() {
    Tick();
    Frames(3);
    RECT client;
    GetClientRect(g_outer, &client);
    POINT corner = {0, 0};
    ClientToScreen(g_outer, &corner);
    const LONG style = GetWindowLongW(g_outer, GWL_STYLE);
    const Place place = {int(corner.x), int(corner.y), int(client.right), int(client.bottom), (style & WS_CAPTION) == WS_CAPTION};
    printf("  %dx%d at %d,%d%s\n", place.width, place.height, place.left, place.top, place.frame ? " with a frame" : "");
    return place;
}
// What the game's own option does to the window.
void GameFullscreen(bool on) {
    static RECT before;
    const LONG style = GetWindowLongW(g_outer, GWL_STYLE);
    if (on) GetWindowRect(g_outer, &before);
    const RECT to = on ? RECT{0, 0, 1920, 1080} : before;
    SetWindowLongW(g_outer, GWL_STYLE, on ? (style & ~WS_OVERLAPPEDWINDOW) | WS_POPUP : (style & ~WS_POPUP) | WS_OVERLAPPEDWINDOW);
    SetWindowPos(g_outer, nullptr, to.left, to.top, to.right - to.left, to.bottom - to.top, SWP_NOZORDER | SWP_FRAMECHANGED);
    g_display[addr::kDisplayFullscreen] = on;
}

// The game's way to get OpenGL functions, so that bsim_drawing.dll answers instead of the driver, and the driver's own.
template <class T>
T Gl(const char* name, bool game = true) {
    const auto get = game ? At<decltype(&wglGetProcAddress)>(Game(addr::kIatWglGetProcAddress)) : &wglGetProcAddress;
    return reinterpret_cast<T>(reinterpret_cast<void*>(get(name)));
}
constexpr GLenum kFramebuffer = 0x8D40, kComplete = 0x8CD5, kColor = 0x8CE0;
using CheckFn = GLenum(WINAPI*)(GLenum);
using BindFn = void(WINAPI*)(GLenum, GLuint);
using GenFn = void(WINAPI*)(GLsizei, GLuint*);
using AttachFn = void(WINAPI*)(GLenum, GLenum, GLenum, GLuint, GLint);

// A picture of a fixed size like the game's, for effects. Its framebuffer is made once and used again later.
GLuint g_framebuffer;
void MakeFramebuffer() {
    GLuint texture;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_2D, texture);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 1280, 720, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);
    Gl<GenFn>("glGenFramebuffers")(1, &g_framebuffer);
    Gl<BindFn>("glBindFramebuffer")(kFramebuffer, g_framebuffer);
    CHECK(Gl<CheckFn>("glCheckFramebufferStatus")(kFramebuffer) != kComplete);  // nothing is attached
    Gl<AttachFn>("glFramebufferTexture2D")(kFramebuffer, kColor, GL_TEXTURE_2D, texture, 0);
    CHECK(Gl<CheckFn>("glCheckFramebufferStatus")(kFramebuffer) == kComplete);
    Gl<BindFn>("glBindFramebuffer")(kFramebuffer, 0);
}
// Whether what bsim_drawing.dll remembers is still what the driver says.
bool AnswersStillRight() {
    bool right = glGetError() == GL_NO_ERROR;
    for (const GLuint framebuffer : {g_framebuffer, GLuint(0)}) {
        Gl<BindFn>("glBindFramebuffer")(kFramebuffer, framebuffer);
        const GLenum answer = Gl<CheckFn>("glCheckFramebufferStatus")(kFramebuffer);
        right = right && answer == kComplete && answer == Gl<CheckFn>("glCheckFramebufferStatus", false)(kFramebuffer);
    }
    return right;
}

void DragMenu(HWND window, int from_x, int from_y, int to_x, int to_y) {
    PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(from_x, from_y));
    Frames(8);  // an edge only reacts after a moment
    PostMessageW(window, WM_LBUTTONDOWN, 0, MAKELPARAM(from_x, from_y));
    Frames(3);
    PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(to_x, to_y));
    Frames(3);
    PostMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(to_x, to_y));
    Frames(5);
}
// The menu's own window: its tabs scroll, and its size can be changed and is saved. The game's window is 1600x900.
void MenuWindow(HWND window) {
    const auto saved = [](const char* key) { return int(GetPrivateProfileIntA("menu", key, 0, ".\\bsrollback.ini")); };
    const auto near_to = [](int value, int wanted) { return value > wanted - 15 && value < wanted + 15; };
    const auto shows = [](const char* tab) {
        const MenuPart* part = FindPart(tab, true);
        return part && part->visible;
    };
    // The menu is 680x460 at 1080 lines. It was put 2 font sizes from the corner while the game's window had 720 lines.
    constexpr float kScale = 900 / 1080.0f;
    constexpr int kLeft = 40 * 720 / 1080, kRight = kLeft + int(680 * kScale), kBottom = kLeft + int(460 * kScale);
    OpenTab("Netplay");
    Frames(30);
    const MenuPart* first = FindPart("Netplay", true);
    if (!first) return;
    const int tabs_y = first->y;
    CHECK(shows("Netplay") && !shows("Training"));
    Picture("menu-tabs-start.ppm");
    Click(window, kRight - 25, tabs_y);  // the arrow
    Frames(40);
    CHECK(!shows("Netplay") && FindPart("Netplay", true)->result);  // still the open one
    Picture("menu-tabs-arrow.ppm");
    const auto wheel = [&](int notches) {
        PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(kLeft + 200, tabs_y));
        for (int i = 0; i < 3; ++i) {
            PostMessageW(window, WM_MOUSEWHEEL, MAKEWPARAM(0, WHEEL_DELTA * notches), 0);
            Frames(15);
        }
    };
    wheel(-1);
    CHECK(shows("Training") && !shows("Netplay"));
    Picture("menu-tabs-end.ppm");
    wheel(1);
    CHECK(shows("Netplay") && !shows("Training"));
    DragMenu(window, kRight - 4, kBottom - 4, 1300, 750);
    CHECK(near_to(saved("width"), 1524) && near_to(saved("height"), 864));
    CHECK(shows("Netplay") && shows("Training"));  // all fit now
    Picture("menu-large.ppm");
    DragMenu(window, 1300 - 2, 750 - 2, 60, 60);
    CHECK(saved("width") == 360 && saved("height") == 220);
    Picture("menu-small.ppm");
    // Opening a tab scrolls to it, and only names that fit show.
    for (const char* tab : {"Replays", "Extensions", "Training", "Netplay", "Menu", "Display"}) {
        OpenTab(tab);
        Frames(40);
        CHECK(shows(tab));
        Picture(std::string("menu-small-") + tab + ".ppm");
    }
    DragMenu(window, kLeft + int(360 * kScale) - 4, kLeft + int(220 * kScale) - 4, kRight - 4, kBottom - 4);
    CHECK(near_to(saved("width"), 680) && near_to(saved("height"), 460));
    // From an edge, and back.
    DragMenu(window, kRight - 1, kLeft + 200, kRight + 99, kLeft + 200);
    CHECK(near_to(saved("width"), 800) && near_to(saved("height"), 460));
    DragMenu(window, kRight + 99, kLeft + 200, kRight - 1, kLeft + 200);
    CHECK(near_to(saved("width"), 680));
}

// bsim_display.dll, on a screen with 1920x1080. The ini has a size of 1600x900.
void Display(HWND window) {
    const auto saved = [](const char* key) { return GetPrivateProfileIntA("extension.display", key, 99, ".\\bsrollback.ini"); };
    CHECK(Logged("display: Windows doesn't scale the picture"));
    // Out of the lobby, or bsim_training.dll would be off.
    reinterpret_cast<void (*)()>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"steam_api.dll"), "TestLeaveLobby")))();
    Frames(80);
    MakeFramebuffer();
    CHECK(Logged("drawing: answers for glCheckFramebufferStatus") && AnswersStillRight());
    Place place = PlaceNow();
    CHECK(place.width == 1600 && place.height == 900 && place.frame);
    CHECK(AnswersStillRight() && !Logged("training is switched off"));
    MenuWindow(window);
    OpenTab("Display");
    Click(window, "Window size");
    Picture("display-list.ppm");
    Click(window, "1280 x 720");
    CHECK(saved("size") == 1);
    place = PlaceNow();
    CHECK(place.width == 1280 && place.height == 720 && place.frame);
    Picture("display-tab.ppm");
    Click(window, "Borderless window");
    CHECK(saved("borderless") == 1);
    const Place borderless = {320, 180, 1280, 720, false};
    CHECK(PlaceNow() == borderless);

    for (int i = 0; i < 2; ++i) {
        GameFullscreen(true);
        CHECK((PlaceNow() == Place{0, 0, 1920, 1080, false}));
        CHECK(AnswersStillRight());
        GameFullscreen(false);
        CHECK(PlaceNow() == borderless && AnswersStillRight());
    }
    // Not in an online match.
    static uint8_t net[0x6000];
    net[addr::kNetSession] = 1;
    At<uint32_t>(Game(addr::kNetPtr)) = uint32_t(reinterpret_cast<uintptr_t>(net));
    Click(window, "Borderless window");
    CHECK(saved("borderless") == 0 && PlaceNow() == borderless);
    CHECK(Logged("training is switched off"));
    At<uint32_t>(Game(addr::kNetPtr)) = 0;
    place = PlaceNow();
    CHECK(place.width == 1280 && place.height == 720 && place.frame);
    Picture("display-end.ppm");
    // What the player does with the mouse stays.
    SetWindowPos(g_outer, nullptr, 10, 20, 1000, 600, SWP_NOZORDER);
    const Place dragged = PlaceNow();
    CHECK(dragged.width < 1000 && PlaceNow() == dragged);
}

// The lists of trainer.dll, which has no settings. They change while the menu shows them.
void Lists(HWND window) {
    HMODULE dll = GetModuleHandleW(L"trainer.dll");
    const auto fill = reinterpret_cast<void (*)(uint32_t)>(reinterpret_cast<void*>(GetProcAddress(dll, "TestList")));
    const auto chosen = reinterpret_cast<int (*)()>(reinterpret_cast<void*>(GetProcAddress(dll, "TestChosen")));
    const auto named = reinterpret_cast<int (*)()>(reinterpret_cast<void*>(GetProcAddress(dll, "TestNamed")));
    OpenTab("trainer");
    Picture("many-list-empty.ppm");
    fill(3);
    Frames(3);
    Picture("many-list-short.ppm");
    CHECK(chosen() == -1);
    fill(5000);
    Frames(3);
    named();
    Frames(1);
    const int names = named();
    CHECK(names > 10 && names < 60);  // only what shows, in both lists
    Click(window, "##entry", 3);
    CHECK(chosen() == 3);
    Picture("many-list-long.ppm");
    fill(uint32_t(-1));  // a mistake
    Frames(3);
    named();
    Frames(1);
    CHECK(named() == 0);
    fill(1);  // the chosen one is gone
    Frames(3);
    Picture("many-list-gone.ppm");
}

// Clicks the switches of Alpha.dll, which can be switched at any time, and beta.dll, which needs a restart.
void Switching(HWND window, const char*(__cdecl* entry)(const char*), const std::string& plain) {
    const std::string alpha = "alpha 2.0", beta = "beta 2.0";
    CHECK(Device() == 1005 && Saved("alpha") == 1);  // its hook works
    Click(window, alpha);
    CHECK(Saved("alpha") == 0 && Device() == 1005);  // only between two ticks
    Tick();
    CHECK(Device() == 5 && Logged("alpha is switched off"));
    Click(window, beta);
    Tick();
    Frames(80);
    CHECK(entry("bsim") == plain + " beta=2.0/4");  // still runs until a restart
    CHECK(Saved("beta") == 0);
    Picture("many-switched.ppm");

    // Not in an online match.
    static uint8_t net[0x6000];
    net[addr::kNetSession] = 1;
    auto& game_net = At<uint32_t>(Game(addr::kNetPtr));
    const uint32_t old_net = game_net;
    game_net = uint32_t(reinterpret_cast<uintptr_t>(net));
    Click(window, alpha);
    Tick();
    CHECK(Saved("alpha") == 1 && Device() == 5);
    Picture("many-waiting.ppm");
    game_net = old_net;
    Tick();
    CHECK(Device() == 1005);
    Frames(80);
    CHECK(entry("bsim") == plain + " alpha=2.0/4 beta=2.0/4");

    // Offline again: trainer.dll comes back, but the save is from before the lobby.
    reinterpret_cast<void (*)()>(reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"steam_api.dll"), "TestLeaveLobby")))();
    Frames(80);
    CHECK(Ask(kLoad) == kNoSave && Ask(kLoadSlot + 3) == kNoSave && Device(addr::kUpdateDevice) == 1005);
    CHECK(Ask(kSave) == 0 && Ask(kLoad) == 0);
    CHECK(Device(addr::kJoystickRefresh) == 5);
    Picture("many-offline.ppm");
    Lists(window);
}

// Loads hitbox data with the game's own function, but from memory. What it frees afterwards isn't the game's.
bool g_archive_read = false;
char __fastcall ArchiveDone(void*, void*) { return g_archive_read; }
void* __fastcall Allocate(void*, void*, uint32_t size, uint32_t) { return calloc(1, size); }
void** __fastcall ForgetPart(void** part, void*, int) {
    *part = nullptr;
    return part;
}

struct Loader {
    alignas(4) uint8_t bytes[addr::kBoxLoaderSize] = {};
    template <class T>
    T& Field(uint32_t offset) { return At<T>(uintptr_t(bytes) + offset); }
    bool Done(uint32_t* error) {
        return reinterpret_cast<bool(__fastcall*)(void*, void*, uint32_t*)>(Game(addr::kBoxLoaderDone))(bytes, nullptr, error);
    }
};

// Hitbox data with one animation, one track and one box.
std::string Boxes() {
    std::string data(0x60, '\0');
    auto put = [&data](size_t at, uint32_t value) { memcpy(&data[at], &value, sizeof(value)); };
    memcpy(&data[0], "RBOX", 4);
    put(0x08, uint32_t(data.size()));
    put(0x0C, 0x30);
    put(0x18, 1 << 16);
    put(0x1C, 1);
    put(0x20, 0x38);
    put(0x24, 0x44);
    put(0x28, 0x50);
    put(0x30, 1);
    put(0x38, 0x3C);
    put(0x3C, 1 << 16);
    put(0x44, 0x48);
    put(0x48, 1 << 16);
    put(0x50, 0x54);
    put(0x54, 7);
    return data;
}

void Load(Loader& loader, const wchar_t* name, std::string data, uint32_t error) {
    static void* functions[8] = {};
    functions[7] = reinterpret_cast<void*>(&ArchiveDone);
    // The state of the read: a virtual function that says whether it is done, a lock, and its error.
    constexpr uint32_t kLock = 0x30, kError = 0x70;
    alignas(4) uint8_t read[0x80] = {};
    At<void**>(uintptr_t(read)) = functions;
    InitializeCriticalSection(&At<CRITICAL_SECTION>(uintptr_t(read) + kLock));
    At<uint32_t>(uintptr_t(read) + kError) = error;
    uint32_t part[5] = {0, 0, 0, uint32_t(data.size()), uint32_t(uintptr_t(data.data()))};
    loader.Field<uint32_t>(0) = uint32_t(Game(addr::kBoxLoaderVtable));
    loader.Field<uint8_t>(addr::kBoxLoaderFromArchive) = 1;
    loader.Field<uint32_t>(addr::kBoxLoaderArchiveRead) = uint32_t(uintptr_t(read));
    loader.Field<uint32_t>(0x30) = uint32_t(uintptr_t(part));
    loader.Field<uint32_t>(addr::kBoxLoaderError) = 0;
    // MSVC's std::wstring: up to 7 letters are in the object, and more are somewhere else.
    const uint32_t length = uint32_t(wcslen(name));
    if (length < 8) memcpy(&loader.Field<wchar_t>(addr::kBoxLoaderName), name, (length + 1) * sizeof(wchar_t));
    else loader.Field<const wchar_t*>(addr::kBoxLoaderName) = name;
    loader.Field<uint32_t>(addr::kBoxLoaderName + 0x10) = length;
    loader.Field<uint32_t>(addr::kBoxLoaderName + addr::kStringCapacity) = length < 8 ? 7 : length;

    uint32_t result = 99;
    g_archive_read = false;
    CHECK(!loader.Done(&result));
    g_archive_read = true;
    CHECK(loader.Done(&result) && result == error);
    CHECK(loader.Done(nullptr));  // the game keeps asking, but it is logged once
    CHECK(memcmp(loader.Field<void*>(addr::kBoxLoaderData), data.data(), data.size()) == 0);
}

// Ends with a crash, for the lines about it in the log. loader_test.sh looks for those.
void Loading() {
    constexpr uint32_t kPartLock = 0x61DFD0, kAllocator = 0x5F3718;
    constexpr uint32_t kForgetPart = 0x08CAB0;
    InitializeCriticalSection(&At<CRITICAL_SECTION>(Game(kPartLock)));
    static void* functions[2] = {nullptr, reinterpret_cast<void*>(&Allocate)};
    static void* allocator = functions;
    static struct { uint32_t ready; void* heaps[4]; } allocators = {1, {&allocator}};
    At<void*>(Game(kAllocator)) = &allocators;
    Jump(kForgetPart, reinterpret_cast<void*>(&ForgetPart));

    static Loader good, damaged, changed, reused;
    std::string cut = Boxes();
    std::fill(cut.begin() + 0x38, cut.end(), '\0');
    Load(good, L"d:\\chara/good_fighter.rbox", Boxes(), 0);
    Load(damaged, L"cut.rbox", cut, 7);
    Load(changed, L"c.rbox", Boxes(), 0);
    Load(reused, L"first.rbox", Boxes(), 0);
    Load(reused, L"second.rbox", Boxes(), 0);
    CHECK(Count("loading: good_fighter.rbox: complete, checksum ") == 1);
    CHECK(Count("loading: c.rbox: complete, checksum ") == 1);
    CHECK(Count("loading: cut.rbox: DAMAGED: an animation is damaged (animation 0); 96 bytes, empty from 0x31, checksum ") == 1);
    CHECK(Count("loading: first.rbox: complete") == 1 && Count("loading: second.rbox: complete") == 1);

    // The game's way to read a file: complete, too short, and not at all.
    if (FILE* file = fopen("short.dat", "wb")) {
        fwrite("0123456789", 1, 10, file);
        fclose(file);
    }
    HANDLE file = CreateFileW(L"short.dat", GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    auto read = At<decltype(&ReadFile)>(Game(addr::kIatReadFile));
    char buffer[100];
    DWORD got = 0;
    CHECK(read(file, buffer, 10, &got, nullptr) && got == 10 && !Logged("READ FAILED"));
    SetFilePointer(file, 4, nullptr, FILE_BEGIN);
    CHECK(read(file, buffer, 100, &got, nullptr) && got == 6 && memcmp(buffer, "456789", 6) == 0);
    CHECK(Count("loading: READ FAILED: got 6 of 100 bytes of short.dat, error 0") == 1);
    CloseHandle(file);
    CHECK(!read(file, buffer, 100, &got, nullptr) && GetLastError() == ERROR_INVALID_HANDLE);
    CHECK(Count("loading: READ FAILED: got 0 of 100 bytes of (unknown), error 6") == 1);
    CHECK(!Logged("CRASH"));

    ++changed.Field<uint8_t*>(addr::kBoxLoaderData)[0x54];
    good.Field<uint32_t>(0) = 0;  // the game freed it, so the log mustn't have it
    puts(g_failed ? "  FAILED" : "  now it crashes");
    if (g_failed) exit(1);
    At<volatile int>(2) = 0;
}

// Frames that wait 20 ms with the game's own Sleep, then the same after the player switches V-Sync off.
void SlowFrames() {
    static uint8_t app[0x1000];
    const auto address = reinterpret_cast<uintptr_t>(app);
    auto& game_app = At<uint32_t>(Game(addr::kGameAppPtr));
    const uint32_t old_app = game_app;
    game_app = uint32_t(address);
    At<float>(address + addr::kAppUpdateTime) = 2000;
    At<float>(address + addr::kAppDrawTime) = 3000;
    for (const uint32_t pacing : {addr::kPacingVsync, addr::kPacingTimer}) {
        At<uint32_t>(address + addr::kAppPacing) = pacing;
        for (int i = 0; i < 125; ++i) {
            At<uint32_t>(address + addr::kAppTicks) += 2;
            At<decltype(&Sleep)>(Game(addr::kIatSleep))(20);
            At<decltype(&glFlush)>(Game(addr::kIatGlFlush))();
            At<decltype(&SwapBuffers)>(Game(addr::kIatSwapBuffers))(g_dc);
        }
    }
    game_app = old_app;
    CHECK(InOrder({"frames: V-Sync on, ", "(asked for 20.00), 2.00 for 2.00 ticks, 3.00 drawing", "frames:   by length: 0 up to 15 ms",
                   "frames: V-Sync off, ", "(asked for 20.00), 2.00 for 2.00 ticks, 3.00 drawing"}));
}

}  // namespace

extern "C" __declspec(dllexport) int __cdecl Run() {
    const std::string name = getenv("CASE") ? getenv("CASE") : "normal";
    const bool rollback = name == "normal" || name == "many" || name == "crashed" || name == "loading" || name == "display", many = name == "many";
    setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(!GetModuleHandleW(L"bsim_rollback.dll"));  // nothing happens before the first big heap
    Jump(addr::kAppTick, reinterpret_cast<void*>(&GameTick));
    for (const uint32_t function : {addr::kPlayerDevice, addr::kUpdateDevice, addr::kJoystickRefresh})
        Jump(function, reinterpret_cast<void*>(&PlayerDevice));
    auto* swap = &At<decltype(&SwapBuffers)>(Game(addr::kIatSwapBuffers));
    DWORD old;
    VirtualProtect(swap, sizeof(*swap), PAGE_READWRITE, &old);
    *swap = &Shown;

    // What WinMain does first. The first one starts the mod.
    auto alloc = [](SIZE_T size) { return At<decltype(&GlobalAlloc)>(Game(addr::kIatGlobalAlloc))(GMEM_FIXED, size); };
    void* small_block = alloc(100);
    CHECK(small_block && !GetModuleHandleW(L"bsim_rollback.dll"));
    // Something else has the file, so that nobody can open it.
    if (name == "blocked") {
        CHECK(CreateFileW(L"bsim\\extensions\\bsim_rollback.dll", GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr) != INVALID_HANDLE_VALUE);
    }
    const bool cannot_load = name == "blocked" || name == "refused" || name == "broken";
    HANDLE player = CreateThread(nullptr, 0, &CloseWarning, nullptr, 0, nullptr);
    void* main_heap = alloc(addr::kMainHeapSize + 0x100);
    void* device_heap = alloc(0x34000100);
    void* other_heap = alloc(0x4000000);
    CHECK(main_heap && device_heap && other_heap);
    if (name == "missing" || cannot_load) {
        WaitForSingleObject(player, INFINITE);
        CHECK(g_warning.find(cannot_load ? "can't be loaded" : "is missing") != std::string::npos);
    } else {
        CHECK(!FindWindowA("#32770", nullptr) && g_warning.empty());
    }
    if (name == "blocked") CHECK(Logged("could not be opened (error 32)") && Logged("left out. Windows can't open"));
    if (name == "refused") CHECK(Logged("bsim_rollback.dll could not be loaded (error 126)"));
    CHECK(Logged("hooks installed before the game started"));
    // The heaps must come from memory that the system watches for writes.
    PVOID pages[4];
    ULONG_PTR count = 4;
    DWORD page_size = 0;
    static_cast<char*>(main_heap)[5] = 1;
    CHECK((GetWriteWatch(0, main_heap, 0x10000, pages, &count, &page_size) == 0 && count == 1) == rollback);
    count = 4;
    CHECK((GetWriteWatch(0, device_heap, 0x10000, pages, &count, &page_size) == 0) == rollback);

    if (rollback) CHECK(Logged("extensions: rollback") && Logged("network version 8, works") && !Logged("NOT AVAILABLE"));
    else CHECK(Logged("ROLLBACK IS NOT AVAILABLE"));
    if (name == "missing") CHECK(Logged("bsim\\bsim_rollback.dll is left out"));  // at its old place
    if (many) {
        // Also the order: by name, without regard to case.
        CHECK(InOrder({"starting bsim_rollback.dll", "starting Alpha.dll", "alpha: loaded", "alpha: on", "alpha 2.0, network version 4, works",
                       "starting beta.dll", "beta: loaded", "beta 2.0", "starting example.dll", "example: on", "example 1.0.0"}));
        CHECK(Logged("copy.dll is left out. This is the same extension as Alpha.dll"));
        CHECK(Logged("changes.dll is left out. This changes how fights play out"));
        CHECK(Logged("false_rollback.dll is left out. Only bsim_rollback.dll"));
        CHECK(Logged("long.dll is left out. This DLL isn't 32-bit"));
        CHECK(Logged("other.dll is left out. This DLL isn't an extension"));
        for (const char* id : {"wrongcount", "wrongkey", "twice", "wronglist"})
            CHECK(Logged((std::string(id) + ": loaded").c_str()) && !Logged((std::string(id) + ": on").c_str()));
        CHECK(!Logged("changes: ") && !Logged("rollback: loaded"));  // no code of theirs ran
    }
    if (name == "crash") exit(3);  // it should have crashed
    if (name == "crashed") CHECK(Logged("crash is off, because the game closed") && !Logged("crash: loaded"));
    if (name == "newer") CHECK(Logged("needs a newer version"));
    if (name == "older") CHECK(Logged("made for an older version"));
    if (name == "broken") CHECK(Logged("bsim_rollback.dll is left out. This isn't a DLL"));
    if (name == "off") CHECK(Logged("switched off"));

    // Ticks, through the hook and through the rollback.
    alignas(16) static uint8_t app[0x10000];
    for (int i = 0; i < 100; ++i) reinterpret_cast<void(__fastcall*)(void*, void*)>(Game(addr::kAppTick))(app, nullptr);
    CHECK(g_ticks == 100 && g_tick_app == app);
    CHECK(Logged("heap tracking on") == rollback);
    CHECK(Logged("example: 60 ticks") == many && !Logged("example: 61 ticks"));
    if (many) CHECK(InOrder({"beta: before the first tick", "alpha: before the first tick", "alpha: after the first tick", "beta: after the first tick"}));

    if (name == "loading") Loading();

    HWND window = Window();
    if (!window) {
        puts("  no OpenGL here");
        return 1;
    }
    if (name == "display") PutInFrame(window);
    WatchMenu();
    HMODULE steam = LoadLibraryW(L"steam_api.dll");
    CHECK(steam);
    Frames(3);
    auto enter = reinterpret_cast<void(__cdecl*)()>(reinterpret_cast<void*>(GetProcAddress(steam, "TestEnterLobby")));
    auto entry = reinterpret_cast<const char*(__cdecl*)(const char*)>(reinterpret_cast<void*>(GetProcAddress(steam, "TestOurEntry")));
    Frames(60);
    if (many) {
        Saving();
        CHECK(Device(addr::kUpdateDevice) == 1005 && Device(addr::kJoystickRefresh) == 1005);
    }
    enter();
    if (many) {
        CHECK(Ask(kSave) == 0);  // trainer.dll is off before this tick, so its last answer stands
        CHECK(Device(addr::kUpdateDevice) == 5 && InOrder({"trainer: off", "trainer is switched off"}));
        CHECK(Device(addr::kJoystickRefresh) == 5 && Logged("stuck left 1 hooks behind"));
    }
    Frames(80);
    printf("  bsim = \"%s\", bsrollback = \"%s\"\n", entry("bsim"), entry("bsrollback"));
    CHECK(std::string(entry("bsrollback")) == (rollback ? "8:0.6.1" : "8:0.6.1:off"));
    const std::string plain = rollback ? "loader=0.6.1 rematch=8 rollback=0.5.2/8" : "loader=0.6.1 rematch=8";
    CHECK(entry("bsim") == plain + (many ? " alpha=2.0/4 beta=2.0/4" : ""));
    Picture(name + "-notes.ppm");
    PostMessageW(window, WM_KEYDOWN, VK_F1, 0);
    PostMessageW(window, WM_KEYUP, VK_F1, 0);
    Frames(20);
    Picture(name + "-netplay.ppm");
    if (rollback) {
        Click(window, "Input delay");  // the middle of the slider
        const UINT delay = GetPrivateProfileIntA("netplay", "input_delay", 0, ".\\bsrollback.ini");
        CHECK(delay > 2 && delay <= 8);
        CHECK(GetPrivateProfileIntA("netplay", "max_rollback", 99, ".\\bsrollback.ini") == 5);  // from the ini, kept
    }
    OpenTab("Lobby");
    Picture(name + "-lobby.ppm");
    if (name == "display") Display(window);
    OpenTab("Extensions");
    Picture(name + "-extensions.ppm");
    if (many) Switching(window, entry, plain);
    if (name == "normal") SlowFrames();
    CHECK(Logged("menu: opened"));
    CHECK(!Logged("CRASH"));
    puts(g_failed ? "  FAILED" : "  PASS");
    return g_failed != 0;
}

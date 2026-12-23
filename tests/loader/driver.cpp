// Runs both DLLs of the mod in the order the game does, in a stand-in for the game (make_host.py): early
// start, heaps, ticks, frames with the menu, and a lobby with other players. No game code runs.
// The case is in the environment variable CASE; loader_test.sh sets up the files for it.
#include <windows.h>

#include <GL/gl.h>

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

#include "../../src/shared/addresses.h"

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
void Frames(int n) {
    for (int i = 0; i < n; ++i) {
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

void Click(HWND window, int x, int y) {
    PostMessageW(window, WM_MOUSEMOVE, 0, MAKELPARAM(x, y));
    Frames(3);
    PostMessageW(window, WM_LBUTTONDOWN, 0, MAKELPARAM(x, y));
    Frames(3);
    PostMessageW(window, WM_LBUTTONUP, 0, MAKELPARAM(x, y));
    Frames(5);
}

}  // namespace

extern "C" __declspec(dllexport) int __cdecl Run() {
    const std::string name = getenv("CASE") ? getenv("CASE") : "normal";
    const bool rollback = name == "normal";
    setvbuf(stdout, nullptr, _IONBF, 0);
    CHECK(!GetModuleHandleW(L"bsim_rollback.dll"));  // nothing happens before the first big heap
    Jump(addr::kAppTick, reinterpret_cast<void*>(&GameTick));
    auto* swap = &At<decltype(&SwapBuffers)>(Game(addr::kIatSwapBuffers));
    DWORD old;
    VirtualProtect(swap, sizeof(*swap), PAGE_READWRITE, &old);
    *swap = &Shown;

    // What WinMain does first. The first one starts the mod.
    auto alloc = [](SIZE_T size) { return At<decltype(&GlobalAlloc)>(Game(addr::kIatGlobalAlloc))(GMEM_FIXED, size); };
    void* small_block = alloc(100);
    CHECK(small_block && !GetModuleHandleW(L"bsim_rollback.dll"));
    void* main_heap = alloc(addr::kMainHeapSize + 0x100);
    void* device_heap = alloc(0x34000100);
    void* other_heap = alloc(0x4000000);
    CHECK(main_heap && device_heap && other_heap);
    CHECK(Logged("hooks installed before the game started"));
    // The heaps must come from memory that the system watches for writes.
    PVOID pages[4];
    ULONG_PTR count = 4;
    DWORD page_size = 0;
    static_cast<char*>(main_heap)[5] = 1;
    CHECK((GetWriteWatch(0, main_heap, 0x10000, pages, &count, &page_size) == 0 && count == 1) == rollback);
    count = 4;
    CHECK((GetWriteWatch(0, device_heap, 0x10000, pages, &count, &page_size) == 0) == rollback);

    if (name == "normal") CHECK(Logged("extensions: rollback") && Logged("network version 8, works") && !Logged("NOT AVAILABLE"));
    else CHECK(Logged("ROLLBACK IS NOT AVAILABLE") == (name != "guide"));
    if (name == "guide") CHECK(Logged("extensions: rollback 1.0.0, network version 0, works"));
    if (name == "missing") CHECK(Logged("is missing"));
    if (name == "newer") CHECK(Logged("was made for interface 1000"));
    if (name == "older") CHECK(Logged("was made for interface 0"));
    if (name == "broken") CHECK(Logged("could not be loaded"));
    if (name == "off") CHECK(Logged("switched off"));

    // Ticks, through the hook and through the rollback.
    alignas(16) static uint8_t app[0x10000];
    for (int i = 0; i < 100; ++i) reinterpret_cast<void(__fastcall*)(void*, void*)>(Game(addr::kAppTick))(app, nullptr);
    CHECK(g_ticks == 100 && g_tick_app == app);
    CHECK(Logged("heap tracking on") == rollback);
    CHECK(Logged("example: 60 ticks") == (name == "guide") && !Logged("example: 61 ticks"));

    HWND window = Window();
    if (!window) {
        puts("  no OpenGL here");
        return 1;
    }
    HMODULE steam = LoadLibraryW(L"steam_api.dll");
    CHECK(steam);
    Frames(3);
    auto enter = reinterpret_cast<void(__cdecl*)()>(reinterpret_cast<void*>(GetProcAddress(steam, "TestEnterLobby")));
    auto entry = reinterpret_cast<const char*(__cdecl*)(const char*)>(reinterpret_cast<void*>(GetProcAddress(steam, "TestOurEntry")));
    Frames(60);
    enter();
    Frames(80);
    printf("  bsim = \"%s\", bsrollback = \"%s\"\n", entry("bsim"), entry("bsrollback"));
    if (name != "guide") CHECK(std::string(entry("bsrollback")) == (rollback ? "8:0.5.0" : "8:0.5.0:off"));
    if (name != "guide") CHECK(std::string(entry("bsim")) == (rollback ? "loader=0.5.0 rematch=8 rollback=0.5.0/8" : "loader=0.5.0 rematch=8"));
    Picture(name + "-notes.ppm");
    PostMessageW(window, WM_KEYDOWN, VK_F1, 0);
    PostMessageW(window, WM_KEYUP, VK_F1, 0);
    Frames(20);
    Picture(name + "-netplay.ppm");
    if (rollback) {
        Click(window, 250, 206);  // the slider for the input delay
        const UINT delay = GetPrivateProfileIntA("netplay", "input_delay", 0, ".\\bsrollback.ini");
        CHECK(delay > 2 && delay <= 8);
        CHECK(GetPrivateProfileIntA("netplay", "max_rollback", 99, ".\\bsrollback.ini") == 5);  // from the ini, kept
    }
    Click(window, 130, 66);
    Picture(name + "-lobby.ppm");
    CHECK(Logged("menu: opened"));
    CHECK(!Logged("CRASH"));
    puts(g_failed ? "  FAILED" : "  PASS");
    return g_failed != 0;
}

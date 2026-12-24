#include "canvas.h"

#include <GL/gl.h>
#include <imgui.h>
#include <backends/imgui_impl_opengl3.h>

#include <algorithm>
#include <array>
#include <cfloat>
#include <cmath>
#include <map>

#include "import.h"
#include "log.h"

namespace bsr {
namespace {

constexpr GLenum kFramebufferBinding = 0x8CA6, kDrawFramebuffer = 0x8CA9;
constexpr GLenum kUnpackBufferBinding = 0x88EF, kUnpackBuffer = 0x88EC, kFramebufferSrgb = 0x8DB9;

float g_scale = 1;  // pixels of the window per dot
// Top left of the game's picture in the window. The picture is 16:9, with black bars around it in other windows.
Point g_corner = {.x = 0, .y = 0};

using BindFn = void(WINAPI*)(GLenum target, GLuint name);

// What Dear ImGui expects, and doesn't set or put back itself.
class GameState {
public:
    GameState()
        : m_bind_framebuffer(FunctionCast<BindFn>(wglGetProcAddress("glBindFramebuffer"))),
          m_bind_buffer(FunctionCast<BindFn>(wglGetProcAddress("glBindBuffer"))),
          m_framebuffer(Number(kFramebufferBinding)),
          m_unpack_buffer(Number(kUnpackBufferBinding)) {
        glPushAttrib(GL_ALL_ATTRIB_BITS);
        glPushClientAttrib(GL_CLIENT_PIXEL_STORE_BIT);
        BindFramebuffer(0);
        BindUnpackBuffer(0);
        glPixelStorei(GL_UNPACK_SKIP_PIXELS, 0);
        glPixelStorei(GL_UNPACK_SKIP_ROWS, 0);
        constexpr std::array<GLenum, 3> kOptionsOff = {GL_ALPHA_TEST, GL_COLOR_LOGIC_OP, kFramebufferSrgb};
        for (const GLenum option : kOptionsOff) { glDisable(option); }
        glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    }
    ~GameState() {
        BindFramebuffer(m_framebuffer);
        BindUnpackBuffer(m_unpack_buffer);
        glPopClientAttrib();
        glPopAttrib();
        // The game checks for OpenGL errors of its own.
        constexpr int kMostErrors = 16;
        for (int i = 0; i < kMostErrors && glGetError() != GL_NO_ERROR; ++i) {}
    }
    GameState(const GameState&) = delete;
    GameState(GameState&&) = delete;
    auto operator=(const GameState&) -> GameState& = delete;
    auto operator=(GameState&&) -> GameState& = delete;

private:
    static auto Number(GLenum name) -> GLuint {
        GLint value = 0;
        glGetIntegerv(name, &value);
        return static_cast<GLuint>(value);
    }
    void BindFramebuffer(GLuint name) const {
        if (m_bind_framebuffer != nullptr) { m_bind_framebuffer(kDrawFramebuffer, name); }
    }
    void BindUnpackBuffer(GLuint name) const {
        if (m_bind_buffer != nullptr) { m_bind_buffer(kUnpackBuffer, name); }
    }

    BindFn m_bind_framebuffer, m_bind_buffer;
    GLuint m_framebuffer, m_unpack_buffer;
};

// The game can get a new OpenGL context. Like the menu, we then start over and leave the old one alone.
// This DLL has its own copy of Dear ImGui, so none of this touches the menu.
auto UseContext(HGLRC game) -> bool {
    static std::map<HGLRC, ImGuiContext*> contexts;  // nullptr: failed
    const auto known = contexts.find(game);
    if (known != contexts.end()) {
        ImGui::SetCurrentContext(known->second);
        return known->second != nullptr;
    }
    constexpr size_t kMostContexts = 16;
    if (contexts.size() >= kMostContexts) { return false; }
    ImGui::SetCurrentContext(nullptr);
    ImGui::SetCurrentContext(ImGui::CreateContext());
    ImGuiIO& imgui_io = ImGui::GetIO();
    imgui_io.IniFilename = nullptr;
    imgui_io.LogFilename = nullptr;
    imgui_io.Fonts->AddFontDefaultVector();  // the menu's
    const bool works = ImGui_ImplOpenGL3_Init();
    if (!works) { LogLine("training: OpenGL setup failed, nothing is drawn"); }
    contexts[game] = works ? ImGui::GetCurrentContext() : nullptr;
    return works;
}

auto Scaled(Point point) -> ImVec2 {
    return {std::round(g_corner.x + (point.x * g_scale)), std::round(g_corner.y + (point.y * g_scale))};
}
auto Packed(Color color) -> ImU32 { return IM_COL32(color.red, color.green, color.blue, color.alpha); }

}  // namespace

Canvas::Canvas(HDC device_context) {
    RECT area = {};
    HGLRC game = wglGetCurrentContext();
    if (game == nullptr || GetClientRect(WindowFromDC(device_context), &area) == 0 || area.right <= 0 ||
        area.bottom <= 0 || !UseContext(game)) {
        return;
    }
    const ImVec2 size = {static_cast<float>(area.right), static_cast<float>(area.bottom)};
    ImGui::GetIO().DisplaySize = size;
    g_scale = std::min(size.x / kWidth, size.y / kHeight);
    g_corner = {.x = (size.x - (kWidth * g_scale)) / 2, .y = (size.y - (kHeight * g_scale)) / 2};
    m_ready = true;
    const GameState state;
    ImGui_ImplOpenGL3_NewFrame();
    ImGui::NewFrame();
    // Nothing on the black bars, because the game may not clear them.
    ImGui::GetBackgroundDrawList()->PushClipRect(Scaled({.x = 0, .y = 0}), Scaled({.x = kWidth, .y = kHeight}));
}

Canvas::~Canvas() {
    if (!m_ready) { return; }
    ImGui::GetBackgroundDrawList()->PopClipRect();
    const GameState state;
    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

void Fill(Point top_left, Point bottom_right, Color color) {
    ImGui::GetBackgroundDrawList()->AddRectFilled(Scaled(top_left), Scaled(bottom_right), Packed(color));
}

void Outline(Point top_left, Point bottom_right, float thickness, Color color) {
    const float line = std::max(std::round(thickness * g_scale), 1.0F);
    ImGui::GetBackgroundDrawList()->AddRect(Scaled(top_left), Scaled(bottom_right), Packed(color), 0, line);
}

void Write(Point top_left, float size, Color color, const std::string& text) {
    ImGui::GetBackgroundDrawList()->AddText(ImGui::GetFont(), size * g_scale, Scaled(top_left), Packed(color),
                                            text.c_str());
}

auto TextWidth(float size, const std::string& text) -> float {
    return ImGui::GetFont()->CalcTextSizeA(size * g_scale, FLT_MAX, 0, text.c_str()).x / g_scale;
}

}  // namespace bsr

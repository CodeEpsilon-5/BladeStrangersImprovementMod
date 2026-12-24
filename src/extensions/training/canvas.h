#pragma once
// Rectangles and text over the finished picture, drawn with Dear ImGui and in the font of the mod's menu.
// Positions are in dots of a picture that is 720 high, from the top left.
#include <windows.h>

#include <cstdint>
#include <string>

namespace bsr {

struct Color {
    uint8_t red, green, blue, alpha;
};
struct Point {
    float x, y;
};

// The place to draw on. The functions below need one that is ready. Everything is drawn once it is gone, and the
// game's OpenGL state is then as it was.
class Canvas {
public:
    static constexpr float kHeight = 720;

    explicit Canvas(HDC device_context);
    ~Canvas();
    Canvas(const Canvas&) = delete;
    Canvas(Canvas&&) = delete;
    auto operator=(const Canvas&) -> Canvas& = delete;
    auto operator=(Canvas&&) -> Canvas& = delete;

    // Not while the window is minimized, or if OpenGL can't do it.
    [[nodiscard]] auto ready() const -> bool { return m_ready; }
    [[nodiscard]] auto width() const -> float { return m_width; }

private:
    float m_width = 0;
    bool m_ready = false;
};

void Fill(Point top_left, Point bottom_right, Color color);
void Outline(Point top_left, Point bottom_right, float thickness, Color color);
void Write(Point top_left, float size, Color color, const std::string& text);
auto TextWidth(float size, const std::string& text) -> float;

}  // namespace bsr

#pragma once
#include <imgui.h>

#include <algorithm>
#include <cfloat>
#include <cmath>
#include <string>

namespace bsr {

// What the mod shows during a match. No game code here, so tests/hud_preview.cpp can draw it.

// The game's picture is 16:9, with black bars around it in other windows.
struct GamePicture {
    explicit GamePicture(ImVec2 screen)
        : height(std::min(screen.y, screen.x * 9 / 16)), width(height * 16 / 9),
          left((screen.x - width) / 2), top((screen.y - height) / 2) {}
    ImVec2 At(float x, float y) const { return {left + width * x, top + height * y}; }  // 0 to 1
    float height, width, left, top;
};

inline ImVec2 HudTextSize(const std::string& s, float px) {
    return ImGui::GetFont()->CalcTextSizeA(px, FLT_MAX, 0, s.c_str());
}
inline void DrawHudText(ImDrawList* out, float x, float middle, float px, ImU32 color, const std::string& s) {
    out->AddText(ImGui::GetFont(), px, {x, middle - px / 2}, color, s.c_str());
}
inline void DrawHudPill(ImDrawList* out, ImVec2 middle, float half_width, float half_height, ImU32 color) {
    out->AddRectFilled({middle.x - half_width, middle.y - half_height}, {middle.x + half_width, middle.y + half_height},
                       color, half_height);
}

// "wins (matches)" below the health bars, next to each player's round-win circles, P1 on the left.
// It grows away from the circles. There is one circle for each round win a match takes; with more
// than the usual two, the score makes room for them on the outside (assumed, never seen).
inline void DrawMatchWins(ImDrawList* out, ImVec2 screen, const int wins[2], int matches, int circles = 2) {
    const GamePicture game(screen);
    const float big = game.height * 0.029f, small = game.height * 0.022f, gap = game.height * 0.006f;
    const std::string played = "(" + std::to_string(matches) + ")";
    const float end = 0.369f - 0.028f * float(std::clamp(circles, 2, 5) - 2);  // where the circles start
    for (int p = 0; p < 2; ++p) {
        const std::string won = std::to_string(wins[p]);
        const float won_width = HudTextSize(won, big).x;
        const float half = (won_width + gap + HudTextSize(played, small).x) / 2, pill = half + 2 * gap;
        ImVec2 middle = game.At(p ? 1 - end : end, 0.182f);
        middle.x += p ? pill : -pill;
        DrawHudPill(out, middle, pill, big / 2 + gap / 2, IM_COL32(0, 0, 0, 170));
        DrawHudText(out, middle.x - half, middle.y, big, IM_COL32(255, 255, 255, 255), won);
        DrawHudText(out, middle.x - half + won_width + gap, middle.y, small, IM_COL32(205, 205, 210, 255), played);
    }
}

// The ping and the longest rollback of the last second, small, above the game's connection icon.
// The two keep their places when the numbers change.
inline void DrawConnection(ImDrawList* out, ImVec2 screen, float ping_ms, int rollback) {
    const GamePicture game(screen);
    const float px = game.height * 0.019f, gap = game.height * 0.009f;
    const std::string ping = "Ping " + std::to_string(std::min(std::lround(ping_ms), 999L)) + " ms";
    const std::string back = "Rollback " + std::to_string(rollback) + (rollback == 1 ? " frame" : " frames");
    const float ping_room = HudTextSize("Ping 999 ms", px).x, back_room = HudTextSize("Rollback 9 frames", px).x;
    const float half = (ping_room + 2 * gap + back_room) / 2;
    const ImVec2 middle = game.At(0.5f, 0.935f);
    const ImU32 color = IM_COL32(225, 225, 230, 255);
    DrawHudPill(out, middle, half + 1.5f * gap, px / 2 + gap / 2, IM_COL32(0, 0, 0, 150));
    DrawHudText(out, middle.x - half, middle.y, px, color, ping);
    DrawHudText(out, middle.x - half + ping_room + 2 * gap, middle.y, px, color, back);
}

}  // namespace bsr

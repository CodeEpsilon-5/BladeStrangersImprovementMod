#pragma once
// Draws what ImGui rendered, without a graphics card, for the preview programs.
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <vector>

// Writes a PAM image (RGBA) to stdout. Call after ImGui::Render().
inline void WriteImage(int w, int h) {
    // One texture, plain alpha blending: enough of a renderer for this.
    const ImDrawData* data = ImGui::GetDrawData();
    ImTextureData* tex = (*data->Textures)[0];
    std::vector<float> out(size_t(w) * h * 4);  // premultiplied
    for (const ImDrawList* list : data->CmdLists)
        for (int i = 0; i + 2 < list->IdxBuffer.Size; i += 3) {
            const ImDrawVert* v[3];
            for (int k = 0; k < 3; ++k) v[k] = &list->VtxBuffer[list->IdxBuffer[i + k]];
            auto edge = [](ImVec2 a, ImVec2 b, float x, float y) { return (b.x - a.x) * (y - a.y) - (b.y - a.y) * (x - a.x); };
            const float area = edge(v[0]->pos, v[1]->pos, v[2]->pos.x, v[2]->pos.y);
            if (area == 0) continue;
            const auto [x0, x1] = std::minmax({v[0]->pos.x, v[1]->pos.x, v[2]->pos.x});
            const auto [y0, y1] = std::minmax({v[0]->pos.y, v[1]->pos.y, v[2]->pos.y});
            for (int y = std::max(0, int(y0)); y < std::min(h, int(y1) + 1); ++y)
                for (int x = std::max(0, int(x0)); x < std::min(w, int(x1) + 1); ++x) {
                    float b[3], c[4] = {}, tu = 0, tv = 0;
                    bool inside = true;
                    for (int k = 0; k < 3; ++k) {
                        const ImVec2 p = v[(k + 1) % 3]->pos, q = v[(k + 2) % 3]->pos;
                        b[k] = edge(p, q, x + 0.5f, y + 0.5f) / area;
                        // A pixel on the line between two triangles belongs to only one of them.
                        const float dx = (q.x - p.x) * (area > 0 ? 1 : -1), dy = (q.y - p.y) * (area > 0 ? 1 : -1);
                        if (b[k] < 0 || (b[k] == 0 && !(dy < 0 || (dy == 0 && dx > 0)))) inside = false;
                    }
                    if (!inside) continue;
                    for (int k = 0; k < 3; ++k) {
                        tu += b[k] * v[k]->uv.x;
                        tv += b[k] * v[k]->uv.y;
                        for (int j = 0; j < 4; ++j) c[j] += b[k] * float(v[k]->col >> (8 * j) & 0xFF) / 255;
                    }
                    const uint8_t* texel = static_cast<const uint8_t*>(tex->GetPixelsAt(
                        std::min(int(tu * tex->Width), tex->Width - 1), std::min(int(tv * tex->Height), tex->Height - 1)));
                    const float alpha = c[3] * texel[tex->BytesPerPixel - 1] / 255.0f;
                    float* o = &out[(size_t(y) * w + x) * 4];
                    for (int j = 0; j < 3; ++j) o[j] = c[j] * alpha + o[j] * (1 - alpha);
                    o[3] = alpha + o[3] * (1 - alpha);
                }
        }
    std::printf("P7\nWIDTH %d\nHEIGHT %d\nDEPTH 4\nMAXVAL 255\nTUPLTYPE RGB_ALPHA\nENDHDR\n", w, h);
    for (size_t i = 0; i < out.size(); i += 4)
        for (int j = 0; j < 4; ++j)
            std::putchar(int(std::lround(255 * (j == 3 ? out[i + 3] : out[i + 3] > 0 ? out[i + j] / out[i + 3] : 0))));
    ImGui::GetIO().Fonts->TexData->SetStatus(ImTextureStatus_OK);
}

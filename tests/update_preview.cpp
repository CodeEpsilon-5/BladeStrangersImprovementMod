// Draws the banner about an update without the game, to look at. Writes a PAM image (RGBA) to stdout.
//   g++ -std=c++20 -Isrc/loader -I$IMGUI tests/update_preview.cpp $IMGUI/imgui{,_draw,_tables,_widgets}.cpp -o preview
//   ./preview WIDTH HEIGHT > update.pam
#include <algorithm>
#include <cstdlib>

#include "preview_image.h"
#include "update_view.h"

int main(int argc, char** argv) {
    if (argc != 3) return 1;
    const int w = std::atoi(argv[1]), h = std::atoi(argv[2]);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {float(w), float(h)};
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    io.Fonts->AddFontDefaultVector();
    // The style of src/loader/menu.cpp.
    ImGuiStyle& style = ImGui::GetStyle();
    ImGui::StyleColorsDark(&style);
    style.WindowRounding = style.FrameRounding = style.GrabRounding = 4;
    style.FontSizeBase = 20;
    style.WindowPadding = {14, 12};
    style.FramePadding = {9, 5};
    style.ItemSpacing = {9, 8};
    const float scale = std::max(float(h) / 1080, 0.6f);
    style.ScaleAllSizes(scale);
    style.FontScaleMain = scale;
    for (int frame = 0; frame < 3; ++frame) {  // the window finds its size in the first ones
        ImGui::NewFrame();
        bsr::DrawUpdateBanner({{"winmm", {0, 7, 0}, {0, 7, 1}}, {"rollback", {0, 5, 2}, {0, 5, 3}}});
        ImGui::Render();
        for (ImTextureData* tex : *ImGui::GetDrawData()->Textures) tex->SetStatus(ImTextureStatus_OK);
    }
    WriteImage(w, h);
}

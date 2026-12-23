// Draws the rematch question without the game, to look at. Writes a PAM image (RGBA) to stdout.
//   g++ -std=c++20 -Isrc/loader -I$IMGUI tests/rematch_preview.cpp $IMGUI/imgui{,_draw,_tables,_widgets}.cpp -o preview
//   ./preview WIDTH HEIGHT NAME ANSWERED MS_LEFT > rematch.pam
#include <cstdint>
#include <cstdlib>

#include "preview_image.h"
#include "rematch_view.h"
#include "rematch_vote.h"

int main(int argc, char** argv) {
    if (argc != 6) return 1;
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
    const auto ms_left = uint32_t(std::atoi(argv[5]));
    const bsr::RematchView view = {argv[3], std::atoi(argv[4]) != 0, false, true,
                                   bsr::RematchVote::kAnswerMs - ms_left >= bsr::RematchVote::kNoAnswerMs, ms_left,
                                   bsr::RematchVote::kAnswerMs};
    for (int frame = 0; frame < 3; ++frame) {  // the window finds its size in the first ones
        ImGui::NewFrame();
        bsr::DrawRematchQuestion(view);
        ImGui::Render();
        for (ImTextureData* tex : *ImGui::GetDrawData()->Textures) tex->SetStatus(ImTextureStatus_OK);
    }
    WriteImage(w, h);
}

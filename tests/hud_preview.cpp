// Draws the score and the connection line without the game, to look at. Writes a PAM image (RGBA) to stdout.
//   g++ -std=c++20 -Isrc/loader -I$IMGUI tests/hud_preview.cpp $IMGUI/imgui{,_draw,_tables,_widgets}.cpp -o preview
//   ./preview WIDTH HEIGHT WINS1 WINS2 MATCHES PING ROLLBACK > hud.pam
#include <array>
#include <cstdlib>

#include "hud_view.h"
#include "preview_image.h"

int main(int argc, char** argv) {
    if (argc != 8) return 1;
    const int w = std::atoi(argv[1]), h = std::atoi(argv[2]);
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DisplaySize = {float(w), float(h)};
    io.BackendFlags |= ImGuiBackendFlags_RendererHasTextures;
    ImGui::NewFrame();
    const std::array<int, 2> wins = {std::atoi(argv[3]), std::atoi(argv[4])};
    bsr::DrawMatchWins(ImGui::GetBackgroundDrawList(), io.DisplaySize, wins, std::atoi(argv[5]));
    bsr::DrawConnection(ImGui::GetBackgroundDrawList(), io.DisplaySize, float(std::atof(argv[6])), std::atoi(argv[7]));
    ImGui::Render();

    WriteImage(w, h);
}

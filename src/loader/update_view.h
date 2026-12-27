#pragma once
#include <imgui.h>

#include <vector>

#include "released_versions.h"

namespace bsr {

// The news about an update, without any game code (tests/update_preview.cpp draws it too).
inline void DrawUpdateText(const std::vector<OldPart>& old_parts) {
    constexpr ImVec4 kTitle = {1.00F, 0.78F, 0.35F, 1};
    ImGui::TextColored(kTitle, "Update available");
    for (const OldPart& part : old_parts) {
        const char* name = part.name == kLoaderPart ? "Improvement Mod" : part.name.c_str();
        ImGui::Text("%s %s (you have %s)", name, VersionText(part.released).c_str(), VersionText(part.installed).c_str());
    }
    // Fixed text, never from the network.
    ImGui::TextWrapped("Download it from github.com/CodeEpsilon-5/BladeStrangersImprovementMod/releases/latest");
}

// At the top of the screen. The mouse and the keyboard go through it to the game.
inline void DrawUpdateBanner(const std::vector<OldPart>& old_parts) {
    constexpr float kWindowAlpha = 0.9F;
    constexpr float kMiddle = 0.5F;
    const ImGuiViewport* view = ImGui::GetMainViewport();
    const float margin = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({view->WorkPos.x + (view->WorkSize.x * kMiddle), view->WorkPos.y + margin}, 0, {kMiddle, 0});
    ImGui::SetNextWindowBgAlpha(kWindowAlpha);
    constexpr ImGuiWindowFlags kFlags = 0U | ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                                        ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                                        ImGuiWindowFlags_NoFocusOnAppearing;
    ImGui::Begin("##update", nullptr, kFlags);
    ImGui::PushTextWrapPos(view->WorkSize.x - (4 * margin));
    DrawUpdateText(old_parts);
    ImGui::PopTextWrapPos();
    ImGui::End();
}

}  // namespace bsr

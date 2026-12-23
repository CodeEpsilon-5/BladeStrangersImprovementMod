#pragma once
#include <imgui.h>

#include <algorithm>
#include <cstdint>
#include <string>

namespace bsr {

// The rematch question, without any game code (tests/rematch_preview.cpp draws it too).
struct RematchView {
    std::string opponent;
    bool answered = false, they_want = false, yes_selected = true;
    bool may_answer = true;  // whether confirm and cancel work yet; moving the selection always does
    uint32_t ms_left = 0, ms_total = 1;  // to answer: for the local player, and after that for the opponent
};

inline void DrawRematchQuestion(const RematchView& v) {
    const ImGuiViewport* view = ImGui::GetMainViewport();
    const float em = ImGui::GetFontSize();
    ImGui::SetNextWindowPos({view->WorkPos.x + view->WorkSize.x / 2, view->WorkPos.y + view->WorkSize.y * 0.7f}, 0, {0.5f, 0.5f});
    ImGui::SetNextWindowSize({20 * em, 0});
    ImGui::SetNextWindowBgAlpha(0.9f);
    ImGui::Begin("##rematch", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                           ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    auto centered = [](const char* text) {
        ImGui::SetCursorPosX(std::max(0.0f, (ImGui::GetWindowWidth() - ImGui::CalcTextSize(text).x) / 2));
        ImGui::TextUnformatted(text);
    };
    auto time_bar = [&] {
        ImGui::ProgressBar(float(v.ms_left) / float(v.ms_total), {-1, 0.4f * em}, "");
    };
    if (v.answered) {
        centered(("Waiting for " + v.opponent + "...").c_str());
        time_bar();
    } else {
        centered(v.they_want ? (v.opponent + " wants a rematch!").c_str() : "Rematch?");
        time_bar();
        ImGui::Spacing();
        const float gap = ImGui::GetStyle().ItemSpacing.x;
        const ImVec2 size = {(ImGui::GetContentRegionAvail().x - gap) / 2, 0};
        auto choice = [&](const char* label, bool selected) {
            ImGui::PushStyleColor(ImGuiCol_Button, ImGui::GetStyleColorVec4(selected ? ImGuiCol_ButtonActive : ImGuiCol_FrameBg));
            ImGui::Button(label, size);
            ImGui::PopStyleColor();
        };
        // Dark while an answer doesn't count, but the selection still shows.
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, v.may_answer ? 1.0f : 0.4f);
        choice("Rematch", v.yes_selected);
        ImGui::SameLine(0, gap);
        choice("Leave", !v.yes_selected);
        ImGui::PopStyleVar();
        ImGui::Spacing();
        centered(("Left or right, then confirm. " + std::to_string((v.ms_left + 999) / 1000) + " s").c_str());
    }
    ImGui::End();
}

}  // namespace bsr

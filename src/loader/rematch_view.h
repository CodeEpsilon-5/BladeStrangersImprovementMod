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

inline void DrawRematchQuestion(const RematchView& question) {
    const ImGuiViewport* view = ImGui::GetMainViewport();
    const float font_size = ImGui::GetFontSize();
    constexpr float kDown = 0.7F;                      // of the screen's height
    constexpr ImVec2 kMiddle = {0.5F, 0.5F};           // of the window, which is there
    constexpr float kWidth = 20;
    constexpr float kBarHeight = 0.4F;    // in font sizes
    constexpr float kWindowAlpha = 0.9F;
    constexpr float kTooEarlyAlpha = 0.4F;
    constexpr uint32_t kSecondMs = 1000;
    ImGui::SetNextWindowPos({view->WorkPos.x + (view->WorkSize.x / 2), view->WorkPos.y + (view->WorkSize.y * kDown)}, 0,
                            kMiddle);
    ImGui::SetNextWindowSize({kWidth * font_size, 0});
    ImGui::SetNextWindowBgAlpha(kWindowAlpha);
    ImGui::Begin("##rematch", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                                           ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    auto centered = [](const char* text) {
        ImGui::SetCursorPosX(std::max(0.0F, (ImGui::GetWindowWidth() - ImGui::CalcTextSize(text).x) / 2));
        ImGui::TextUnformatted(text);
    };
    auto time_bar = [&] {
        ImGui::ProgressBar(float(question.ms_left) / float(question.ms_total), {-1, kBarHeight * font_size}, "");
    };
    if (question.answered) {
        centered(("Waiting for " + question.opponent + "...").c_str());
        time_bar();
    } else {
        centered(question.they_want ? (question.opponent + " wants a rematch!").c_str() : "Rematch?");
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
        ImGui::PushStyleVar(ImGuiStyleVar_Alpha, question.may_answer ? 1.0F : kTooEarlyAlpha);
        choice("Rematch", question.yes_selected);
        ImGui::SameLine(0, gap);
        choice("Leave", !question.yes_selected);
        ImGui::PopStyleVar();
        ImGui::Spacing();
        centered(
            ("Left or right, then confirm. " + std::to_string((question.ms_left + kSecondMs - 1) / kSecondMs) + " s")
                .c_str());
    }
    ImGui::End();
}

}  // namespace bsr

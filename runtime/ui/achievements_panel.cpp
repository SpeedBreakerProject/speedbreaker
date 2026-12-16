// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Achievements > Show Achievements: the list on a panel of its
// own over the menu, as the console showed it apart from its settings
// (PR #5: the list beside the options didn't look right). At the top the
// count and the gamerscore, with a bar; then one row per achievement, its
// icon and name, its gamerscore in the accent once unlocked, dimmed before;
// at the bottom what the row under the cursor is for and when it unlocked.
// Back, B or Esc returns to the page. Drawn inside the settings window, as the
// update dialog is (a popup there: the menu's B is the panel's meanwhile).
#include <stdafx.h>
#include "ui.h"

#include <game/achievements.h>

#include <imgui.h>
#include <imgui_internal.h>

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <string>

namespace ui
{
    namespace
    {
        constexpr const char* kPopup = "achievements";
        bool s_openRequested = false;
        bool s_focusFirst = false;
        uint32_t s_cursor = 0;  // the achievement under the cursor (its id); 0: none

        std::string When(int64_t time)
        {
            if (time <= 0)
                return {};
            const std::time_t t = std::time_t(time);
            char date[48] = "";
            if (const std::tm* local = std::localtime(&t))
                std::strftime(date, sizeof(date), "%Y-%m-%d %H:%M", local);
            return date;
        }
    }

    void OpenAchievementsPanel()
    {
        fprintf(stderr, "[settings] menu: Show Achievements\n");
        s_openRequested = true;
    }

    bool AchievementsPanelOpen()
    {
        return ImGui::IsPopupOpen(kPopup);
    }

    void ForgetAchievementsPanel()
    {
        s_openRequested = false;
        s_cursor = 0;
        s_focusFirst = false;
    }

    bool DrawAchievementsPanel()
    {
        if (s_openRequested)
        {
            s_openRequested = false;
            s_focusFirst = true;
            s_cursor = 0;
            ImGui::OpenPopup(kPopup);
        }
        if (!ImGui::IsPopupOpen(kPopup))
            return false;

        const float s = Scale();
        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float width = std::min(viewport->WorkSize.x - 2 * kSpaceL * s, 820.0f * s);
        const float height = std::min(viewport->WorkSize.y - 2 * kSpaceL * s, 620.0f * s);
        ImGui::SetNextWindowPos(viewport->GetWorkCenter(), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
        ImGui::SetNextWindowSize(ImVec2(width, height), ImGuiCond_Always);
        constexpr ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove |
            ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse;
        // Opaque: the page's rows mustn't show through.
        ImVec4 background = ImGui::GetStyleColorVec4(ImGuiCol_PopupBg);
        background.w = 1.0f;
        ImGui::PushStyleColor(ImGuiCol_PopupBg, background);
        const bool open = ImGui::BeginPopupModal(kPopup, nullptr, flags);
        ImGui::PopStyleColor();
        if (!open)
            return false;

        const auto& all = achievements::Data().achievements;
        int total = 0;
        for (const achievements::Achievement& a : all)
            total += a.gamerscore;
        const int unlocked = achievements::UnlockedCount(), score = achievements::UnlockedScore();
        const std::string hint = std::to_string(unlocked) + " of " + std::to_string(all.size()) + " unlocked   " +
            std::to_string(score) + " / " + std::to_string(total) + "G";
        TitleText("Achievements", hint.c_str());
        // The bar: the share of the gamerscore earned.
        ImGui::PushStyleVar(ImGuiStyleVar_FrameRounding, 3.0f * s);
        ImGui::ProgressBar(total > 0 ? float(score) / float(total) : 0.0f, ImVec2(-FLT_MIN, 6.0f * s), "");
        ImGui::PopStyleVar();
        ImGui::Dummy(ImVec2(0, kSpaceXS * s));

        // Keep three lines for the description and date, plus the button row.
        const float line = ImGui::GetTextLineHeightWithSpacing();
        const float footer = line * 3.0f + ImGui::GetFrameHeight() + kSpaceS * s + ImGui::GetStyle().ItemSpacing.y * 2;
        const float rowHeight = 44.0f * s;
        const float icon = 34.0f * s;
        if (ImGui::BeginChild("list", ImVec2(0, -footer), ImGuiChildFlags_NavFlattened))
        {
            // Let the scrolling child loop its own navigation, including D-pad repeats.
            ImGui::NavMoveRequestTryWrapping(ImGui::GetCurrentWindow(), ImGuiNavMoveFlags_LoopY);
            ImDrawList* draw = ImGui::GetWindowDrawList();
            const float valueWidth = ImGui::CalcTextSize("350G").x;
            uint32_t hovered = 0;
            for (const achievements::Achievement& a : all)
            {
                const bool got = achievements::IsUnlocked(a.id);
                ImGui::PushID(int(a.id));
                if (s_focusFirst)
                    ImGui::SetKeyboardFocusHere();
                const ImVec2 pos = ImGui::GetCursorScreenPos();
                ImGui::Selectable("##row", false, ImGuiSelectableFlags_None, ImVec2(0, rowHeight));
                if (s_focusFirst)
                {
                    ImGui::SetItemDefaultFocus();
                    ImGui::SetScrollHereY(0.5f);
                    s_focusFirst = false;
                }
                if (ImGui::IsItemFocused())
                    s_cursor = a.id;
                if (ImGui::IsItemHovered())
                    hovered = a.id;
                const float mid = (ImGui::GetItemRectMin().y + ImGui::GetItemRectMax().y) * 0.5f;
                const ImVec2 i0(pos.x + kSpaceS * s, mid - icon * 0.5f), i1(i0.x + icon, i0.y + icon);
                if (ImTextureData* tex = AchievementIcon(a.imageId))
                    draw->AddImageRounded(tex->GetTexRef(), i0, i1, ImVec2(0, 0), ImVec2(1, 1),
                        got ? IM_COL32_WHITE : IM_COL32(110, 110, 110, 170), icon * 0.5f);
                else
                    draw->AddCircleFilled(ImVec2(i0.x + icon * 0.5f, mid), icon * 0.5f, ImGui::GetColorU32(ImGuiCol_FrameBg));
                const float textX = i1.x + kSpaceM * s;
                const float right = ImGui::GetItemRectMax().x - kSpaceL * s;
                draw->PushClipRect(ImVec2(textX, i0.y), ImVec2(right - valueWidth - kSpaceM * s, i1.y), true);
                draw->AddText(ImVec2(textX, CentredTextTop(mid)), ImGui::GetColorU32(got ? ImGuiCol_Text : ImGuiCol_TextDisabled),
                    a.name.c_str());
                draw->PopClipRect();
                const std::string value = std::to_string(a.gamerscore) + "G";
                draw->AddText(ImVec2(right - ImGui::CalcTextSize(value.c_str()).x, CentredTextTop(mid)),
                    got ? ImGui::GetColorU32(ImGuiCol_PlotLines) : ImGui::GetColorU32(ImGuiCol_TextDisabled), value.c_str());
                ImGui::PopID();
            }
            // The description follows the mouse even above the focused row.
            if (hovered)
                s_cursor = hovered;
        }
        ImGui::EndChild();

        // What the row under the cursor is for.
        ImGui::Separator();
        const achievements::Achievement* a = s_cursor ? achievements::Data().Find(s_cursor) : nullptr;
        if (a)
        {
            int64_t time = 0;
            const bool got = achievements::IsUnlocked(a->id, &time);
            ImGui::PushTextWrapPos(0.0f);
            ImGui::TextUnformatted((got ? a->unlocked : a->locked).c_str());
            ImGui::PopTextWrapPos();
            if (got)
            {
                const std::string when = When(time);
                PushAccentText();
                ImGui::Text("Unlocked%s%s", when.empty() ? "" : " ", when.c_str());
                PopAccentText();
            }
            else
                ImGui::TextDisabled("Locked");
        }
        else
        {
            ImGui::TextDisabled(" ");
            ImGui::TextDisabled(" ");
        }
        // Keep navigation in the list, even if a click on Back is dragged off.
        ButtonRowAtBottom();
        ImGui::PushItemFlag(ImGuiItemFlags_NoNav | ImGuiItemFlags(ImGuiItemFlags_NoFocus), true);
        const bool back = ImGui::Button("Back");
        ImGui::PopItemFlag();
        ImGui::SameLine();
        const char* legend = "D-pad: choose   B: back";
        ImGui::SetCursorPosX(std::max(ImGui::GetCursorPosX(), ImGui::GetWindowContentRegionMax().x - ImGui::CalcTextSize(legend).x));
        ImGui::TextDisabled("%s", legend);

        if (back || ImGui::IsKeyPressed(ImGuiKey_GamepadFaceRight, false) || ImGui::IsKeyPressed(ImGuiKey_Escape, false))
        {
            ImGui::CloseCurrentPopup();
            ForgetAchievementsPanel();
        }
        ImGui::EndPopup();
        return true;
    }
}

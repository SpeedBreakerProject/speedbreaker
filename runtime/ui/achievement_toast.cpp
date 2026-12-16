// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The achievement notification (game/achievements.h): a disc with the
// achievement's icon pops up at the bottom centre of the screen, opens into
// a capsule ("Achievement unlocked", "10G – Defeat Ho Seun "Sonny""), holds
// for four seconds and closes back, a sound with its opening and another with
// its closing (apu/chime.h). Several take
// turns. It sits above the one-line toasts' place, clear of the game's
// pursuit meter, and waits while the settings menu or a panel is up.
// Drawn on ImGui's foreground list: no window, no input. Sizes are points at
// 720 points of window height, times Scale().
#include <stdafx.h>
#include "ui.h"

#include <apu/chime.h>
#include <game/achievements.h>
#include <user/settings.h>

#include <imgui.h>
#include <imgui_internal.h>  // RegisterUserTexture
#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>

namespace ui
{
    namespace
    {
        // Seconds of each step.
        constexpr double kPop = 0.25, kOpen = 0.45, kTextIn = 0.20, kHold = 4.0, kTextOut = 0.20, kClose = 0.45,
                         kShrink = 0.30, kGap = 0.25;
        constexpr double kTotal = kPop + kOpen + kTextIn + kHold + kTextOut + kClose + kShrink;

        const ImVec4 kAccent(1.00f, 0.66f, 0.12f, 1.00f);       // ui.cpp's
        const ImVec4 kPanel(0.055f, 0.065f, 0.085f, 0.95f);     // ui.cpp's panel
        const ImVec4 kText(0.93f, 0.94f, 0.96f, 1.00f);

        using Clock = std::chrono::steady_clock;
        bool s_showing = false;
        uint16_t s_id = 0;
        double s_elapsed = 0.0;   // seconds into this one (stopped while waiting)
        bool s_closeSounded = false;
        Clock::time_point s_last{}, s_nextAllowed{};

        // Icons by SPA image id (nullptr: none to be had), made once.
        std::unordered_map<uint32_t, ImTextureData*> s_icons;
    }

    ImTextureData* AchievementIcon(uint32_t imageId)
    {
        if (auto it = s_icons.find(imageId); it != s_icons.end())
            return it->second;
        ImTextureData* tex = nullptr;
#if SDL_VERSION_ATLEAST(3, 4, 0)
        const auto png = achievements::Data().Image(imageId);
        if (!png.empty())
            if (SDL_IOStream* io = SDL_IOFromConstMem(png.data(), png.size()))
                if (SDL_Surface* loaded = SDL_LoadPNG_IO(io, true))
                {
                    if (SDL_Surface* rgba = SDL_ConvertSurface(loaded, SDL_PIXELFORMAT_RGBA32))  // R, G, B, A bytes
                    {
                        tex = IM_NEW(ImTextureData)();
                        tex->Create(ImTextureFormat_RGBA32, rgba->w, rgba->h);
                        tex->UseColors = true;
                        auto* out = static_cast<unsigned char*>(tex->GetPixels());
                        for (int y = 0; y < rgba->h; y++)
                            std::memcpy(out + size_t(y) * rgba->w * 4, static_cast<const unsigned char*>(rgba->pixels) + size_t(y) * rgba->pitch,
                                size_t(rgba->w) * 4);
                        ImGui::RegisterUserTexture(tex);
                        SDL_DestroySurface(rgba);
                    }
                    SDL_DestroySurface(loaded);
                }
        if (!tex)
            fprintf(stderr, "[achievements] icon %u couldn't be read: %s\n", imageId, SDL_GetError());
#endif
        s_icons[imageId] = tex;
        return tex;
    }

    namespace
    {
        float Clamp01(double x) { return float(std::clamp(x, 0.0, 1.0)); }
        float EaseOutCubic(float t) { return 1.0f - (1.0f - t) * (1.0f - t) * (1.0f - t); }
        float EaseInCubic(float t) { return t * t * t; }
        // Past 1 and back: the pop.
        float EaseOutBack(float t)
        {
            constexpr float c1 = 1.70158f, c3 = c1 + 1.0f;
            const float u = t - 1.0f;
            return 1.0f + c3 * u * u * u + c1 * u * u;
        }

        ImU32 Col(const ImVec4& c, float alpha) { return ImGui::GetColorU32(ImVec4(c.x, c.y, c.z, c.w * alpha)); }

        bool Waiting()
        {
            return SettingsOpen() || HasModal();
        }
    }

    bool AchievementToastActive()
    {
        return s_showing || achievements::NotificationsWaiting();
    }

    void DrawAchievementToast()
    {
        const Clock::time_point now = Clock::now();
        const double dt = s_last == Clock::time_point{} ? 0.0 : std::chrono::duration<double>(now - s_last).count();
        s_last = now;
        if (Waiting())
            return;  // the clock stops: it carries on where it was once the menu closes
        if (!s_showing)
        {
            if (now < s_nextAllowed || !achievements::PopNotification(s_id))
                return;
            if (!achievements::Data().Find(s_id))
                return;
            s_showing = true;
            s_elapsed = 0.0;
            s_closeSounded = false;
            if (settings::GetBool(settings::Id::AchievementSound))
                apu::PlayAchievementChime(apu::Chime::Open);
        }
        else
            s_elapsed += std::min(dt, 0.1);  // a long frame (a load) doesn't skip the show
        if (s_elapsed >= kTotal)
        {
            s_showing = false;
            s_nextAllowed = now + std::chrono::milliseconds(int(kGap * 1000));
            s_last = {};
            return;
        }
        const achievements::Achievement* a = achievements::Data().Find(s_id);
        if (!a)
        {
            s_showing = false;
            return;
        }

        // Where the step is.
        const double t = s_elapsed;
        const double openAt = kPop, textAt = openAt + kOpen, holdAt = textAt + kTextIn, textOutAt = holdAt + kHold,
                     closeAt = textOutAt + kTextOut, shrinkAt = closeAt + kClose;
        // The close's sound from the capsule starting to close: its drop
        // lands as the disc goes (apu/chime_synth.h kCloseDropAt).
        if (t >= closeAt && !s_closeSounded)
        {
            s_closeSounded = true;
            if (settings::GetBool(settings::Id::AchievementSound))
                apu::PlayAchievementChime(apu::Chime::Close);
        }
        float scale = 1.0f, open = 1.0f, text = 1.0f;
        if (t < openAt)
            scale = EaseOutBack(Clamp01(t / kPop)), open = 0.0f, text = 0.0f;
        else if (t < textAt)
            open = EaseOutCubic(Clamp01((t - openAt) / kOpen)), text = 0.0f;
        else if (t < holdAt)
            text = Clamp01((t - textAt) / kTextIn);
        else if (t < textOutAt)
            ;
        else if (t < closeAt)
            text = 1.0f - Clamp01((t - textOutAt) / kTextOut);
        else if (t < shrinkAt)
            open = 1.0f - EaseInCubic(Clamp01((t - closeAt) / kClose)), text = 0.0f;
        else
            scale = 1.0f - EaseInCubic(Clamp01((t - shrinkAt) / kShrink)), open = 0.0f, text = 0.0f;

        const float s = Scale();
        ImFont* font = ImGui::GetFont();
        const float bodySize = ImGui::GetFontSize();
        const float smallSize = bodySize * 0.78f;
        const std::string line1 = "Achievement unlocked";
        const std::string line2 = std::to_string(a->gamerscore) + "G \xE2\x80\x93 " + a->name;  // en dash
        const float textWidth = std::max(font->CalcTextSizeA(smallSize, FLT_MAX, 0.0f, line1.c_str()).x,
            font->CalcTextSizeA(bodySize, FLT_MAX, 0.0f, line2.c_str()).x);

        const ImGuiViewport* viewport = ImGui::GetMainViewport();
        const float disc = 56.0f * s;
        const float radius = disc * 0.5f;
        const float pad = kSpaceM * s, endPad = kSpaceL * s * 1.5f;
        const float fullWidth = std::min(disc + pad + textWidth + endPad, viewport->WorkSize.x - 2 * kSpaceL * s);
        // Above the one-line toasts (ui.cpp DrawToast: kSpaceL from the
        // bottom, a line and kSpaceS padding each side), with a gap.
        const float bottom = viewport->WorkPos.y + viewport->WorkSize.y - kSpaceL * s - (bodySize + 2 * kSpaceS * s) - kSpaceL * s;
        const ImVec2 centre(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f, bottom - radius);

        const float width = (disc + (fullWidth - disc) * open) * scale;
        const float height = disc * scale;
        if (width < 1.0f || height < 1.0f)
            return;
        const ImVec2 p0(centre.x - width * 0.5f, centre.y - height * 0.5f), p1(centre.x + width * 0.5f, centre.y + height * 0.5f);
        ImDrawList* draw = ImGui::GetForegroundDrawList();
        const float rounding = height * 0.5f;
        draw->AddRectFilled(p0, p1, Col(kPanel, 1.0f), rounding);
        draw->AddRect(p0, p1, Col(kAccent, 1.0f), rounding, 0, std::max(1.0f, 2.0f * s * scale));

        // The icon, in a circle at the capsule's left end.
        const float iconSize = (disc - 12.0f * s) * scale;
        const ImVec2 iconCentre(p0.x + height * 0.5f, centre.y);
        const ImVec2 i0(iconCentre.x - iconSize * 0.5f, iconCentre.y - iconSize * 0.5f), i1(i0.x + iconSize, i0.y + iconSize);
        if (ImTextureData* tex = AchievementIcon(a->imageId))
            draw->AddImageRounded(tex->GetTexRef(), i0, i1, ImVec2(0, 0), ImVec2(1, 1), IM_COL32_WHITE, iconSize * 0.5f);
        else
            draw->AddCircleFilled(iconCentre, iconSize * 0.5f, Col(kAccent, 0.85f));

        if (text > 0.0f)
        {
            const float x = p0.x + disc + pad;
            const float block = smallSize + kSpaceXS * s + bodySize;
            const float y = centre.y - block * 0.5f;
            draw->PushClipRect(ImVec2(x, p0.y), ImVec2(p1.x - endPad * 0.5f, p1.y), true);
            draw->AddText(font, smallSize, ImVec2(x, y), Col(kAccent, text), line1.c_str());
            draw->AddText(font, bodySize, ImVec2(x, y + smallSize + kSpaceXS * s), Col(kText, text), line2.c_str());
            draw->PopClipRect();
        }
    }
}

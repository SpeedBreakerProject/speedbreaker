// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
// On-screen touch controls overlay (Android and iOS): Dear ImGui drawing,
// SDL finger routing, and optional accelerometer steering into hid/input.h.
#include <stdafx.h>
#include "ui.h"

#include <game/controller_remap.h>
#include <hid/input.h>
#include <hid/touch_controls.h>
#include <hid/wheel.h>
#include <user/settings.h>

#include <imgui.h>
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>

namespace ui
{
    namespace
    {
        hid::touch::Tracker s_tracker;
        hid::touch::Layout s_layout;
        hid::touch::Rect s_displayRect{ 0.0f, 0.0f, 1280.0f, 720.0f };
        bool s_hasLayout = false;
        hid::touch::LayoutMode s_lastMode = hid::touch::LayoutMode::Buttons;
        bool s_lastExtras = false;

        SDL_Sensor* s_accel = nullptr;
        bool s_accelTried = false;
        float s_tiltFiltered = 0.0f;
        bool s_tiltSeeded = false;
        float s_tiltLx = 0.0f;

        constexpr bool IsMobilePlatform()
        {
#if defined(__ANDROID__) || (defined(__APPLE__) && TARGET_OS_IOS)
            return true;
#else
            return false;
#endif
        }

        struct ResolvedLayout
        {
            hid::touch::LayoutMode mode = hid::touch::LayoutMode::Buttons;
            bool showExtras = false;
        };

        ResolvedLayout ResolveLayoutMode()
        {
            const bool autoMenus = settings::GetInt(settings::Id::TouchMenuControls) == int32_t(settings::TouchMenuMode::Auto);
            if (autoMenus && game::controller::InMenu())
                return { hid::touch::LayoutMode::Menu, false };
            const bool tilt = settings::GetInt(settings::Id::TouchLayout) == int32_t(settings::TouchLayoutMode::Tilt);
            return { tilt ? hid::touch::LayoutMode::Tilt : hid::touch::LayoutMode::Buttons, !autoMenus };
        }

        void CloseAccel()
        {
            if (s_accel)
            {
                SDL_CloseSensor(s_accel);
                s_accel = nullptr;
            }
            s_accelTried = false;
            s_tiltFiltered = 0.0f;
            s_tiltSeeded = false;
            s_tiltLx = 0.0f;
        }

        void EnsureAccel(bool wanted)
        {
            if (!wanted)
            {
                CloseAccel();
                return;
            }
            if (s_accel || s_accelTried)
                return;
            s_accelTried = true;
            if (!SDL_InitSubSystem(SDL_INIT_SENSOR))
            {
                fprintf(stderr, "[touch] SDL sensor init failed: %s\n", SDL_GetError());
                return;
            }
            int count = 0;
            SDL_SensorID* ids = SDL_GetSensors(&count);
            for (int i = 0; ids && i < count; i++)
            {
                if (SDL_GetSensorTypeForID(ids[i]) != SDL_SENSOR_ACCEL)
                    continue;
                s_accel = SDL_OpenSensor(ids[i]);
                if (s_accel)
                {
                    fprintf(stderr, "[touch] accelerometer opened: %s\n", SDL_GetSensorName(s_accel));
                    break;
                }
            }
            SDL_free(ids);
            if (!s_accel)
                fprintf(stderr, "[touch] no accelerometer found for tilt steering\n");
        }

        float LateralAccelFromSensor(const float data[3])
        {
            SDL_Window* window = GetWindow();
            const SDL_DisplayID display = window ? SDL_GetDisplayForWindow(window) : 0;
            const SDL_DisplayOrientation natural = display ? SDL_GetNaturalDisplayOrientation(display) : SDL_ORIENTATION_PORTRAIT;
            const SDL_DisplayOrientation current = display ? SDL_GetCurrentDisplayOrientation(display) : SDL_ORIENTATION_LANDSCAPE;
            if (natural == SDL_ORIENTATION_LANDSCAPE)
                return current == SDL_ORIENTATION_LANDSCAPE_FLIPPED ? data[0] : -data[0];
            switch (current)
            {
            case SDL_ORIENTATION_LANDSCAPE_FLIPPED:
                return -data[1];
            case SDL_ORIENTATION_PORTRAIT:
                return -data[0];
            case SDL_ORIENTATION_PORTRAIT_FLIPPED:
                return data[0];
            case SDL_ORIENTATION_LANDSCAPE:
            default:
                return data[1];
            }
        }

        float SampleTiltSteering()
        {
            EnsureAccel(true);
            if (!s_accel)
                return 0.0f;
            SDL_UpdateSensors();
            float data[3] = {};
            if (!SDL_GetSensorData(s_accel, data, 3))
                return s_tiltLx;
            const float lateral = LateralAccelFromSensor(data);
            if (!std::isfinite(lateral))
                return s_tiltLx;
            if (!s_tiltSeeded)
            {
                s_tiltFiltered = lateral;
                s_tiltSeeded = true;
            }
            else
            {
                s_tiltFiltered += (lateral - s_tiltFiltered) * 0.28f;
            }
            s_tiltLx = hid::touch::TiltSteerValue(s_tiltFiltered, settings::GetInt(settings::Id::TouchTiltSensitivity));
            return s_tiltLx;
        }

        void RefreshLayout()
        {
            const float w = s_displayRect.w > 0.0f ? s_displayRect.w : 1280.0f;
            const float h = s_displayRect.h > 0.0f ? s_displayRect.h : 720.0f;
            hid::touch::Rect work{ 0.0f, 0.0f, w, h };
            SDL_Window* window = GetWindow();
            SDL_Rect safe{};
            if (window && SDL_GetWindowSafeArea(window, &safe) && safe.w > 0 && safe.h > 0)
            {
                const float x0 = std::clamp(float(safe.x), 0.0f, w);
                const float y0 = std::clamp(float(safe.y), 0.0f, h);
                const float x1 = std::clamp(float(safe.x + safe.w), x0, w);
                const float y1 = std::clamp(float(safe.y + safe.h), y0, h);
                if (x1 - x0 >= 1.0f && y1 - y0 >= 1.0f)
                    work = { x0, y0, x1 - x0, y1 - y0 };
            }
            const ResolvedLayout resolved = ResolveLayoutMode();
            if (s_hasLayout && (resolved.mode != s_lastMode || resolved.showExtras != s_lastExtras))
            {
                s_tracker.Clear();
                hid::SetTouchInput(hid::TouchInput{});
            }
            s_lastMode = resolved.mode;
            s_lastExtras = resolved.showExtras;
            s_layout = hid::touch::BuildLayout(work, settings::GetInt(settings::Id::TouchScale), resolved.mode, resolved.showExtras, 0.0f);
            s_hasLayout = true;
        }

        void PushInput(const hid::touch::InputState& state)
        {
            static const bool s_log = std::getenv("NFSMW_INPUT_LOG") != nullptr;
            if (s_log)
            {
                static uint16_t lastButtons = 0;
                static float lastLt = 0.0f, lastRt = 0.0f;
                if (state.buttons != lastButtons || state.lt != lastLt || state.rt != lastRt)
                {
                    lastButtons = state.buttons;
                    lastLt = state.lt;
                    lastRt = state.rt;
                    fprintf(stderr, "[touch] buttons=0x%04X lt=%.2f rt=%.2f lx=%.2f\n",
                        unsigned(state.buttons), double(state.lt), double(state.rt), double(state.lx));
                }
            }
            hid::SetTouchInput({ state.buttons, state.lt, state.rt, state.lx, state.AnyGameInput() });
        }

        ImU32 Color(float r, float g, float b, float a)
        {
            return ImGui::ColorConvertFloat4ToU32(ImVec4(r, g, b, std::clamp(a, 0.0f, 1.0f)));
        }

        void DrawCenteredText(ImDrawList* dl, ImFont* font, float size, const ImVec2& center, ImU32 col, const char* text)
        {
            if (!text || !*text)
                return;
            const ImVec2 extent = font->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
            dl->AddText(font, size, ImVec2(std::round(center.x - extent.x * 0.5f), std::round(center.y - extent.y * 0.5f)), col, text);
        }

        void DrawTriangle(ImDrawList* dl, const ImVec2& center, float radius, int dir, ImU32 col)
        {
            ImVec2 a, b, c;
            switch (dir)
            {
            case 0:
                a = ImVec2(center.x, center.y - radius);
                b = ImVec2(center.x + radius * 0.9f, center.y + radius * 0.7f);
                c = ImVec2(center.x - radius * 0.9f, center.y + radius * 0.7f);
                break;
            case 1:
                a = ImVec2(center.x, center.y + radius);
                b = ImVec2(center.x - radius * 0.9f, center.y - radius * 0.7f);
                c = ImVec2(center.x + radius * 0.9f, center.y - radius * 0.7f);
                break;
            case 2:
                a = ImVec2(center.x - radius, center.y);
                b = ImVec2(center.x + radius * 0.7f, center.y - radius * 0.9f);
                c = ImVec2(center.x + radius * 0.7f, center.y + radius * 0.9f);
                break;
            default:
                a = ImVec2(center.x + radius, center.y);
                b = ImVec2(center.x - radius * 0.7f, center.y + radius * 0.9f);
                c = ImVec2(center.x - radius * 0.7f, center.y - radius * 0.9f);
                break;
            }
            dl->AddTriangleFilled(a, b, c, col);
        }

        void DrawTiltBar(ImDrawList* dl, const hid::touch::Rect& bar, float lx, float s, float opacity)
        {
            if (bar.Empty())
                return;
            const float rounding = bar.h * 0.5f;
            dl->AddRectFilled(ImVec2(bar.x, bar.y), ImVec2(bar.Right(), bar.Bottom()), Color(0.055f, 0.065f, 0.085f, 0.44f * opacity), rounding);
            dl->AddRect(ImVec2(bar.x, bar.y), ImVec2(bar.Right(), bar.Bottom()), Color(1.0f, 1.0f, 1.0f, 0.36f * opacity), rounding, 0, 1.2f * s);
            const float cx = bar.CenterX();
            const float cy = bar.CenterY();
            dl->AddLine(ImVec2(cx, bar.y + 2.0f * s), ImVec2(cx, bar.Bottom() - 2.0f * s), Color(1.0f, 1.0f, 1.0f, 0.30f * opacity), 1.2f * s);
            const float dotX = cx + std::clamp(lx, -1.0f, 1.0f) * (bar.w * 0.5f - bar.h * 0.5f);
            const ImU32 dotCol = std::abs(lx) > 0.01f ? Color(1.0f, 0.66f, 0.12f, 0.92f * opacity) : Color(1.0f, 1.0f, 1.0f, 0.72f * opacity);
            dl->AddCircleFilled(ImVec2(dotX, cy), bar.h * 0.46f, dotCol, 16);
        }
    }

    bool TouchControlsActive()
    {
        if (!Ready() || SettingsOpen() || HasModal())
            return false;
        const auto mode = static_cast<settings::TouchControlsMode>(settings::GetInt(settings::Id::TouchControls));
        if (mode == settings::TouchControlsMode::On)
            return true;
        if (mode == settings::TouchControlsMode::Off)
            return false;
        return IsMobilePlatform() && !hid::PlayerOneGamepad() && !hid::wheel::Playing();
    }

    void ClearTouchControls()
    {
        s_tracker.Clear();
        CloseAccel();
        hid::SetTouchInput(hid::TouchInput{});
    }

    void ShutdownTouchControls()
    {
        ClearTouchControls();
    }

    void SyncTouchDisplaySize(float width, float height)
    {
        if (width > 0.0f && height > 0.0f)
            s_displayRect = { 0.0f, 0.0f, width, height };
    }

    bool ProcessTouchFinger(const SDL_TouchFingerEvent& f)
    {
        if (f.touchID == SDL_MOUSE_TOUCHID || f.touchID == SDL_PEN_TOUCHID ||
            SDL_GetTouchDeviceType(f.touchID) != SDL_TOUCH_DEVICE_DIRECT)
            return false;
        if (!TouchControlsActive())
        {
            if (!s_tracker.Empty() || s_accel)
                ClearTouchControls();
            return false;
        }
        if (!s_hasLayout)
        {
            int w = 0, h = 0;
            if (SDL_Window* window = GetWindow())
                SDL_GetWindowSize(window, &w, &h);
            if (w > 0 && h > 0)
                SyncTouchDisplaySize(float(w), float(h));
            RefreshLayout();
        }
        const float x = f.x * s_displayRect.w;
        const float y = f.y * s_displayRect.h;
        bool handled = false;
        switch (f.type)
        {
        case SDL_EVENT_FINGER_DOWN:
            handled = s_tracker.OnDown(s_layout, uint64_t(f.fingerID), x, y);
            break;
        case SDL_EVENT_FINGER_MOTION:
            handled = s_tracker.OnMotion(s_layout, uint64_t(f.fingerID), x, y);
            break;
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED:
            handled = s_tracker.OnUp(uint64_t(f.fingerID));
            break;
        default:
            return false;
        }
        if (s_tracker.TakeMenuPressed())
        {
            ClearTouchControls();
            OpenSettings();
            return true;
        }
        hid::touch::InputState state = s_tracker.Sample(s_layout);
        if (hid::touch::UsesTilt(s_layout.mode))
            state.lx = s_tiltLx;
        PushInput(state);
        return handled;
    }

    void DrawTouchControls()
    {
        if (!TouchControlsActive())
        {
            if (!s_tracker.Empty() || s_accel)
                ClearTouchControls();
            return;
        }
        const ImVec2 display = ImGui::GetIO().DisplaySize;
        SyncTouchDisplaySize(display.x, display.y);
        RefreshLayout();

        const bool menuMode = s_layout.mode == hid::touch::LayoutMode::Menu;
        const bool tiltMode = hid::touch::UsesTilt(s_layout.mode);
        EnsureAccel(tiltMode);
        hid::touch::InputState state = s_tracker.Sample(s_layout);
        if (tiltMode)
            state.lx = SampleTiltSteering();
        PushInput(state);

        const float opacity = std::clamp(float(settings::GetInt(settings::Id::TouchOpacity)) / 100.0f, 0.2f, 1.0f);
        const float s = s_layout.scale;
        ImDrawList* dl = ImGui::GetBackgroundDrawList();
        ImFont* font = ImGui::GetFont();

        if (tiltMode)
            DrawTiltBar(dl, s_layout.tiltBar, state.lx, s, opacity);

        // Slide-combo bridge between GAS and NOS in Buttons layout.
        if (s_layout.mode == hid::touch::LayoutMode::Buttons)
        {
            const hid::touch::Rect& gas = s_layout.shapes[size_t(hid::touch::Control::Gas)].rect;
            const hid::touch::Rect& nos = s_layout.shapes[size_t(hid::touch::Control::B)].rect;
            const float halfW = 10.0f * s;
            const ImU32 bridgeCol = state.gasNosCombo ? Color(0.20f, 0.68f, 1.0f, 0.62f * opacity) : Color(1.0f, 1.0f, 1.0f, 0.16f * opacity);
            dl->AddRectFilled(ImVec2(gas.CenterX() - halfW, nos.Bottom() - 2.0f * s), ImVec2(gas.CenterX() + halfW, gas.y + 2.0f * s), bridgeCol, halfW);
        }

        for (const hid::touch::Shape& shape : s_layout.shapes)
        {
            if (shape.control == hid::touch::Control::Count || shape.rect.Empty())
                continue;
            const hid::touch::Rect& r = shape.rect;
            const ImVec2 p0(r.x, r.y);
            const ImVec2 p1(r.Right(), r.Bottom());
            const ImVec2 center(r.CenterX(), r.CenterY());
            const bool held = hid::touch::Held(state, shape.control);

            const bool isMenu = shape.control == hid::touch::Control::Menu;
            const bool isTop = shape.control == hid::touch::Control::Back || shape.control == hid::touch::Control::Start ||
                               shape.control == hid::touch::Control::Menu || shape.control == hid::touch::Control::LB ||
                               shape.control == hid::touch::Control::RB;
            const bool isBrake = shape.control == hid::touch::Control::Brake;
            const bool isGas = shape.control == hid::touch::Control::Gas;
            const bool isNos = !menuMode && shape.control == hid::touch::Control::B;
            const bool isSb = !menuMode && shape.control == hid::touch::Control::X;
            const bool isMenuOk = menuMode && shape.control == hid::touch::Control::A;
            const bool isMenuBack = menuMode && shape.control == hid::touch::Control::B;

            ImU32 fill = Color(0.055f, 0.065f, 0.085f, (held ? 0.65f : 0.42f) * opacity);
            ImU32 border = Color(1.0f, 1.0f, 1.0f, (held ? 0.90f : 0.42f) * opacity);
            ImU32 textCol = Color(0.95f, 0.96f, 0.98f, (held ? 1.0f : 0.85f) * opacity);
            ImU32 subCol = Color(0.75f, 0.78f, 0.84f, (held ? 0.95f : 0.65f) * opacity);

            if (isBrake || isMenuBack)
            {
                if (held)
                    fill = Color(0.86f, 0.24f, 0.20f, 0.62f * opacity);
                border = held ? Color(1.0f, 0.55f, 0.50f, 0.95f * opacity) : Color(0.95f, 0.42f, 0.38f, 0.52f * opacity);
            }
            else if (isGas || isMenuOk)
            {
                if (held)
                    fill = Color(0.18f, 0.74f, 0.36f, 0.60f * opacity);
                border = held ? Color(0.55f, 0.96f, 0.66f, 0.95f * opacity) : Color(0.42f, 0.88f, 0.56f, 0.52f * opacity);
            }
            else if (isNos)
            {
                if (held)
                    fill = Color(0.16f, 0.58f, 0.96f, 0.65f * opacity);
                border = held ? Color(0.58f, 0.82f, 1.0f, 0.95f * opacity) : Color(0.36f, 0.70f, 1.0f, 0.58f * opacity);
            }
            else if (isSb)
            {
                if (held)
                    fill = Color(0.12f, 0.72f, 0.78f, 0.62f * opacity);
                border = held ? Color(0.56f, 0.94f, 0.98f, 0.95f * opacity) : Color(0.36f, 0.82f, 0.88f, 0.55f * opacity);
            }
            else if (held || isMenu)
            {
                const float borderA = held ? 0.95f : 0.68f;
                fill = held ? Color(1.0f, 0.66f, 0.12f, 0.58f * opacity) : Color(0.10f, 0.11f, 0.13f, 0.52f * opacity);
                border = Color(1.0f, 0.66f, 0.12f, borderA * opacity);
                if (isMenu)
                    textCol = Color(1.0f, 0.76f, 0.32f, 0.95f * opacity);
            }

            const float stroke = (held ? 2.4f : 1.4f) * s;
            if (shape.circle)
            {
                const float radius = r.w * 0.5f;
                dl->AddCircleFilled(center, radius, fill, 36);
                dl->AddCircle(center, radius, border, 36, stroke);
            }
            else
            {
                const float rounding = std::min(r.w, r.h) * (shape.control == hid::touch::Control::Steer ? 0.28f : isTop ? 0.28f : 0.22f);
                dl->AddRectFilled(p0, p1, fill, rounding);
                dl->AddRect(p0, p1, border, rounding, 0, stroke);
            }

            switch (shape.control)
            {
            case hid::touch::Control::Steer:
            {
                const ImU32 leftCol = state.lx < -0.01f ? Color(1.0f, 0.66f, 0.12f, 0.95f * opacity) : textCol;
                const ImU32 rightCol = state.lx > 0.01f ? Color(1.0f, 0.66f, 0.12f, 0.95f * opacity) : textCol;
                dl->AddLine(ImVec2(center.x, r.y + r.h * 0.22f), ImVec2(center.x, r.Bottom() - r.h * 0.22f), Color(1.0f, 1.0f, 1.0f, 0.22f * opacity), 1.5f * s);
                DrawTriangle(dl, ImVec2(r.x + r.w * 0.24f, center.y), 18.0f * s, 2, leftCol);
                DrawTriangle(dl, ImVec2(r.x + r.w * 0.76f, center.y), 18.0f * s, 3, rightCol);
                if (state.steerHeld)
                {
                    const float indicatorX = center.x + state.lx * (r.w * 0.36f);
                    dl->AddCircleFilled(ImVec2(indicatorX, center.y), 10.0f * s, Color(1.0f, 0.66f, 0.12f, 0.85f * opacity), 20);
                }
                break;
            }
            case hid::touch::Control::DpadUp:
                DrawTriangle(dl, center, (menuMode ? 12.0f : tiltMode ? 9.5f : 11.0f) * s, 0, textCol);
                break;
            case hid::touch::Control::DpadDown:
                DrawTriangle(dl, center, (menuMode ? 12.0f : tiltMode ? 9.5f : 11.0f) * s, 1, textCol);
                break;
            case hid::touch::Control::DpadLeft:
                DrawTriangle(dl, center, (menuMode ? 12.0f : tiltMode ? 9.5f : 11.0f) * s, 2, textCol);
                break;
            case hid::touch::Control::DpadRight:
                DrawTriangle(dl, center, (menuMode ? 12.0f : tiltMode ? 9.5f : 11.0f) * s, 3, textCol);
                break;
            default:
            {
                const bool hasSub = shape.sublabel && *shape.sublabel;
                const float mainSize = (isTop ? 13.0f : shape.circle ? 18.0f : 19.0f) * s;
                const float subSize = (isTop ? 9.5f : 13.0f) * s;
                if (hasSub)
                {
                    const float up = isTop ? 4.5f * s : 7.0f * s;
                    const float down = isTop ? 7.0f * s : 12.0f * s;
                    DrawCenteredText(dl, font, mainSize, ImVec2(center.x, center.y - up), textCol, shape.label);
                    DrawCenteredText(dl, font, subSize, ImVec2(center.x, center.y + down), subCol, shape.sublabel);
                }
                else
                {
                    DrawCenteredText(dl, font, mainSize, center, textCol, shape.label);
                }
                break;
            }
            }
        }
    }
}

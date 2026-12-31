// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Cross-platform on-screen touch controls (Android, iOS): layout geometry,
// hit-testing, tilt steering math, and multi-touch state machine. Header-only
// and SDL-free so tests/touch_controls_test.cpp exercises it directly.
#pragma once
#include <hid/key_map.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace hid::touch
{
    enum class LayoutMode : uint8_t
    {
        Buttons = 0,
        Tilt = 1,
        Menu = 2,
    };

    enum class Control : uint8_t
    {
        Steer,
        DpadUp,
        DpadDown,
        DpadLeft,
        DpadRight,
        Gas,
        Brake,
        A,
        B,
        X,
        Y,
        LB,
        RB,
        Back,
        Start,
        Menu,
        Count
    };
    constexpr size_t kControls = size_t(Control::Count);

    constexpr bool UsesTilt(LayoutMode mode)
    {
        return mode == LayoutMode::Tilt;
    }

    struct Rect
    {
        float x = 0.0f;
        float y = 0.0f;
        float w = 0.0f;
        float h = 0.0f;

        constexpr float CenterX() const { return x + w * 0.5f; }
        constexpr float CenterY() const { return y + h * 0.5f; }
        constexpr float Right() const { return x + w; }
        constexpr float Bottom() const { return y + h; }
        constexpr bool Empty() const { return w <= 0.0f || h <= 0.0f; }
    };

    struct Shape
    {
        Control control = Control::Count;
        Rect rect;
        bool circle = false;
        const char* label = "";
        const char* sublabel = "";
        uint16_t button = 0;  // XInput bit for button controls
    };

    struct Layout
    {
        LayoutMode mode = LayoutMode::Buttons;
        bool showExtras = false;
        std::array<Shape, kControls> shapes{};
        Rect tiltBar;  // non-interactive gauge in tilt mode
        float scale = 1.0f;
        float hitSlop = 8.0f;
    };

    struct InputState
    {
        uint16_t buttons = 0;
        float lt = 0.0f;
        float rt = 0.0f;
        float lx = 0.0f;
        bool steerHeld = false;
        bool gasNosCombo = false;
        bool menuPressed = false;
        uint32_t heldMask = 0;  // bit (1u << size_t(Control))

        constexpr bool AnyGameInput() const
        {
            return buttons != 0 || lt > 0.0f || rt > 0.0f || lx != 0.0f;
        }
    };

    constexpr bool Held(const InputState& s, Control c)
    {
        return (s.heldMask & (1u << uint32_t(c))) != 0;
    }

    inline float ComputeScale(const Rect& work, int scalePercent)
    {
        const float base = std::clamp(work.h / 720.0f, 0.55f, 3.0f);
        float s = base * std::clamp(float(scalePercent) / 100.0f, 0.75f, 1.40f);
        if (work.w > 0.0f && work.h > 0.0f)
        {
            const float fitX = std::max(0.45f, (work.w - 32.0f) / 620.0f);
            const float fitY = std::max(0.45f, (work.h - 24.0f) / 420.0f);
            s = std::min(s, std::min(fitX, fitY));
        }
        return s;
    }

    // `screenTop` (< 0 uses work.y) pins the slim top bar to the top screen edge.
    inline Layout BuildLayout(const Rect& work, int scalePercent = 100, LayoutMode mode = LayoutMode::Buttons,
        bool showExtras = false, float screenTop = -1.0f)
    {
        Layout out;
        out.mode = mode;
        out.showExtras = showExtras;
        const float s = ComputeScale(work, scalePercent);
        out.scale = s;
        out.hitSlop = 8.0f * s;

        const float left = work.x;
        const float right = work.Right();
        const float bottom = work.Bottom();
        const float mx = 24.0f * s;
        const float my = 22.0f * s;

        auto set = [&](Control c, Rect r, bool circle, const char* label, const char* sub, uint16_t btn = 0) {
            out.shapes[size_t(c)] = { c, r, circle, label, sub, btn };
        };
        auto circleRect = [](float cx, float cy, float radius) {
            return Rect{ cx - radius, cy - radius, radius * 2.0f, radius * 2.0f };
        };
        auto addDpad = [&](float x, float y, float size, float gap) {
            const float step = size + gap;
            set(Control::DpadUp, { x + step, y, size, size }, false, "", "", keymap::button::DpadUp);
            set(Control::DpadDown, { x + step, y + step * 2.0f, size, size }, false, "", "", keymap::button::DpadDown);
            set(Control::DpadLeft, { x, y + step, size, size }, false, "", "", keymap::button::DpadLeft);
            set(Control::DpadRight, { x + step * 2.0f, y + step, size, size }, false, "", "", keymap::button::DpadRight);
        };

        // Slim top bar pinned flush to the very top edge with wide spacing.
        const float topY = (screenTop >= 0.0f ? screenTop : work.y) + 2.0f * s;
        const float sideH = 30.0f * s;
        const float sideW = 74.0f * s;
        set(Control::LB, { left + mx, topY, sideW, sideH }, false, "LB", "", keymap::button::LeftShoulder);
        set(Control::RB, { right - mx - sideW, topY, sideW, sideH }, false, "CAM", "RB", keymap::button::RightShoulder);

        const float backW = 68.0f * s;
        const float startW = 74.0f * s;
        const float menuW = 74.0f * s;
        const float topGap = 36.0f * s;
        const float topH = 28.0f * s;
        const float rowX = work.CenterX() - (backW + topGap + startW + topGap + menuW) * 0.5f;
        set(Control::Back, { rowX, topY, backW, topH }, false, "BACK", "", keymap::button::Back);
        set(Control::Start, { rowX + backW + topGap, topY, startW, topH }, false, "START", "", keymap::button::Start);
        set(Control::Menu, { rowX + backW + topGap + startW + topGap, topY, menuW, topH }, false, "MENU", "");

        if (mode == LayoutMode::Menu)
        {
            const float dpadSize = 60.0f * s;
            const float dpadGap = 6.0f * s;
            const float dpadTotal = dpadSize * 3.0f + dpadGap * 2.0f;
            addDpad(left + mx + 12.0f * s, bottom - my - dpadTotal - 16.0f * s, dpadSize, dpadGap);

            const float r = 38.0f * s;
            const float offset = 80.0f * s;
            const float cx = right - mx - 12.0f * s - offset - r;
            const float cy = bottom - my - 16.0f * s - offset - r;
            set(Control::A, circleRect(cx, cy + offset, r), true, "OK", "A", keymap::button::A);
            set(Control::B, circleRect(cx + offset, cy, r), true, "BACK", "B", keymap::button::B);
            set(Control::X, circleRect(cx - offset, cy, r), true, "X", "", keymap::button::X);
            set(Control::Y, circleRect(cx, cy - offset, r), true, "Y", "", keymap::button::Y);
            return out;
        }

        if (mode == LayoutMode::Tilt)
        {
            const Rect gas{ right - mx - 108.0f * s, bottom - my - 132.0f * s, 108.0f * s, 132.0f * s };
            const Rect brk{ gas.x - 16.0f * s - 104.0f * s, bottom - my - 110.0f * s, 104.0f * s, 110.0f * s };
            set(Control::Gas, gas, false, "GAS", "RT");
            set(Control::Brake, brk, false, "BRK", "LT");

            // Symmetric boost pedals on the left: NOS outer, Speedbreaker inner.
            const Rect nos{ left + mx, bottom - my - 132.0f * s, 108.0f * s, 132.0f * s };
            const Rect sb{ nos.Right() + 16.0f * s, bottom - my - 110.0f * s, 104.0f * s, 110.0f * s };
            set(Control::B, nos, false, "NOS", "B", keymap::button::B);
            set(Control::X, sb, false, "SB", "X", keymap::button::X);

            const float barW = 148.0f * s;
            const float barH = 12.0f * s;
            out.tiltBar = { work.CenterX() - barW * 0.5f, bottom - my - barH - 6.0f * s, barW, barH };

            if (showExtras)
            {
                const float dpadSize = 44.0f * s;
                const float dpadGap = 4.0f * s;
                const float dpadTotal = dpadSize * 3.0f + dpadGap * 2.0f;
                addDpad(left + mx, nos.y - 22.0f * s - dpadTotal, dpadSize, dpadGap);
                set(Control::A, circleRect(sb.CenterX(), sb.y - 22.0f * s - 32.0f * s, 32.0f * s), true, "HB", "A", keymap::button::A);
                set(Control::Y, circleRect(gas.CenterX(), gas.y - 22.0f * s - 28.0f * s, 28.0f * s), true, "LOOK", "Y", keymap::button::Y);
            }
            return out;
        }

        const Rect steer{ left + mx, bottom - my - 104.0f * s, 250.0f * s, 104.0f * s };
        set(Control::Steer, steer, false, "", "");

        const Rect gas{ right - mx - 108.0f * s, bottom - my - 134.0f * s, 108.0f * s, 134.0f * s };
        const Rect brk{ gas.x - 16.0f * s - 104.0f * s, bottom - my - 110.0f * s, 104.0f * s, 110.0f * s };
        set(Control::Gas, gas, false, "GAS", "RT");
        set(Control::Brake, brk, false, "BRK", "LT");

        // Tight vertical gap so sliding from GAS up onto NOS activates both together.
        const float nosR = 38.0f * s;
        const float nosCx = gas.CenterX();
        const float nosCy = gas.y - 14.0f * s - nosR;
        const float hbR = 38.0f * s;
        const float hbCx = brk.CenterX();
        const float hbCy = brk.y - 24.0f * s - hbR;
        const float sbR = 33.0f * s;
        const float sbCx = hbCx - 90.0f * s;
        const float sbCy = hbCy + 14.0f * s;

        set(Control::B, circleRect(nosCx, nosCy, nosR), true, "NOS", "B", keymap::button::B);
        set(Control::A, circleRect(hbCx, hbCy, hbR), true, "HB", "A", keymap::button::A);
        set(Control::X, circleRect(sbCx, sbCy, sbR), true, "SB", "X", keymap::button::X);

        if (showExtras)
        {
            const float dpadSize = 52.0f * s;
            const float dpadGap = 4.0f * s;
            const float dpadTotal = dpadSize * 3.0f + dpadGap * 2.0f;
            addDpad(steer.CenterX() - dpadTotal * 0.5f, steer.y - 22.0f * s - dpadTotal, dpadSize, dpadGap);
            set(Control::Y, circleRect(nosCx, nosCy - nosR - 18.0f * s - 30.0f * s, 30.0f * s), true, "LOOK", "Y", keymap::button::Y);
        }
        return out;
    }

    inline float SteerValue(const Rect& rect, float x)
    {
        if (rect.w <= 0.0f)
            return 0.0f;
        const float t = std::clamp(((x - rect.x) / rect.w) * 2.0f - 1.0f, -1.0f, 1.0f);
        constexpr float kDead = 0.10f;
        constexpr float kFull = 0.72f;
        const float a = std::abs(t);
        if (a <= kDead)
            return 0.0f;
        const float mag = std::min(1.0f, (a - kDead) / (kFull - kDead));
        return t < 0.0f ? -mag : mag;
    }

    // Converts signed lateral proper acceleration (m/s^2, positive when tilted
    // right) into left-stick X in [-1, 1].
    inline float TiltSteerValue(float lateralAccel, int sensitivityPercent = 100)
    {
        constexpr float kGravity = 9.80665f;
        constexpr float kDeadSin = 0.045f;
        const float sens = std::clamp(float(sensitivityPercent) / 100.0f, 0.50f, 2.00f);
        const float fullSin = std::clamp(0.42f / sens, 0.18f, 0.85f);
        const float norm = lateralAccel / kGravity;
        const float a = std::abs(norm);
        if (a <= kDeadSin)
            return 0.0f;
        const float linear = std::min(1.0f, (a - kDeadSin) / (fullSin - kDeadSin));
        const float curved = std::pow(linear, 1.15f);
        return norm < 0.0f ? -curved : curved;
    }

    inline Control HitTest(const Layout& layout, float x, float y)
    {
        Control best = Control::Count;
        bool bestInside = false;
        float bestDistSq = 1e30f;
        const float slop = layout.hitSlop;

        for (const Shape& shape : layout.shapes)
        {
            if (shape.control == Control::Count || shape.rect.Empty())
                continue;
            const float cx = shape.rect.CenterX();
            const float cy = shape.rect.CenterY();
            bool inside = false;
            bool withinSlop = false;
            if (shape.circle)
            {
                const float r = shape.rect.w * 0.5f;
                const float dx = x - cx;
                const float dy = y - cy;
                const float d2 = dx * dx + dy * dy;
                inside = d2 <= r * r;
                withinSlop = d2 <= (r + slop) * (r + slop);
            }
            else
            {
                inside = x >= shape.rect.x && x <= shape.rect.Right() && y >= shape.rect.y && y <= shape.rect.Bottom();
                withinSlop = x >= shape.rect.x - slop && x <= shape.rect.Right() + slop &&
                             y >= shape.rect.y - slop && y <= shape.rect.Bottom() + slop;
            }
            if (!withinSlop)
                continue;
            const float dx = x - cx;
            const float dy = y - cy;
            const float distSq = dx * dx + dy * dy;
            if (best == Control::Count || (inside && !bestInside) || (inside == bestInside && distSq < bestDistSq))
            {
                best = shape.control;
                bestInside = inside;
                bestDistSq = distSq;
            }
        }
        return best;
    }

    class Tracker
    {
    public:
        static constexpr size_t kMaxFingers = 16;

        bool OnDown(const Layout& layout, uint64_t fingerId, float x, float y)
        {
            const Control hit = HitTest(layout, x, y);
            if (hit == Control::Count)
                return false;
            for (size_t i = 0; i < m_count; i++)
                if (m_fingers[i].id == fingerId)
                {
                    m_fingers[i] = { fingerId, hit, x, y, false };
                    if (hit == Control::Menu)
                        m_menuPressed = true;
                    return true;
                }
            if (m_count < kMaxFingers)
            {
                m_fingers[m_count++] = { fingerId, hit, x, y, false };
                if (hit == Control::Menu)
                    m_menuPressed = true;
            }
            return true;
        }

        bool OnMotion(const Layout& layout, uint64_t fingerId, float x, float y)
        {
            for (size_t i = 0; i < m_count; i++)
                if (m_fingers[i].id == fingerId)
                {
                    Finger& f = m_fingers[i];
                    f.x = x;
                    f.y = y;
                    if (f.control == Control::Gas && layout.mode == LayoutMode::Buttons)
                    {
                        const Rect& nos = layout.shapes[size_t(Control::B)].rect;
                        const Rect& gas = layout.shapes[size_t(Control::Gas)].rect;
                        if (!nos.Empty())
                        {
                            const float slop = layout.hitSlop;
                            const bool inColumn = std::abs(x - nos.CenterX()) <= std::max(gas.w, nos.w) * 0.65f + slop;
                            if (!f.comboNos && inColumn && y <= nos.Bottom() + slop * 0.5f)
                                f.comboNos = true;
                            else if (f.comboNos && (!inColumn || y > nos.Bottom() + slop * 1.2f))
                                f.comboNos = false;
                        }
                    }
                    return true;
                }
            return false;
        }

        bool OnUp(uint64_t fingerId)
        {
            for (size_t i = 0; i < m_count; i++)
                if (m_fingers[i].id == fingerId)
                {
                    for (size_t j = i + 1; j < m_count; j++)
                        m_fingers[j - 1] = m_fingers[j];
                    m_count--;
                    return true;
                }
            return false;
        }

        void Clear()
        {
            m_count = 0;
            m_menuPressed = false;
        }

        bool Empty() const { return m_count == 0; }

        bool TakeMenuPressed()
        {
            const bool pressed = m_menuPressed;
            m_menuPressed = false;
            return pressed;
        }

        InputState Sample(const Layout& layout) const
        {
            InputState state;
            for (size_t i = 0; i < m_count; i++)
            {
                const Finger& f = m_fingers[i];
                state.heldMask |= 1u << uint32_t(f.control);
                switch (f.control)
                {
                case Control::Steer:
                    state.lx = SteerValue(layout.shapes[size_t(Control::Steer)].rect, f.x);
                    state.steerHeld = true;
                    break;
                case Control::Gas:
                    state.rt = 1.0f;
                    if (f.comboNos)
                    {
                        state.buttons |= layout.shapes[size_t(Control::B)].button;
                        state.heldMask |= 1u << uint32_t(Control::B);
                        state.gasNosCombo = true;
                    }
                    break;
                case Control::Brake:
                    state.lt = 1.0f;
                    break;
                case Control::Menu:
                    break;
                default:
                    state.buttons |= layout.shapes[size_t(f.control)].button;
                    break;
                }
            }
            return state;
        }

    private:
        struct Finger
        {
            uint64_t id = 0;
            Control control = Control::Count;
            float x = 0.0f;
            float y = 0.0f;
            bool comboNos = false;
        };

        std::array<Finger, kMaxFingers> m_fingers{};
        size_t m_count = 0;
        bool m_menuPressed = false;
    };
}

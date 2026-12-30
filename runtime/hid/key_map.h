// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Xbox 360 controller primitives for keyboard and wheel mapping: the 24
// hardware inputs on an Xbox 360 pad, XInput button bits, and how held
// inputs combine into a pad state (`Resolved`). Game-specific action tables
// and Control Type layouts live under game/ (shared hid/ stays free of any
// single game's actions).
//
// Header only and SDL-free; tests/key_map_test.cpp checks the rules.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

namespace hid::keymap
{
    enum class Control : uint8_t
    {
        RightTrigger, LeftTrigger,
        LeftStickLeft, LeftStickRight, LeftStickUp, LeftStickDown,
        A, B, X, Y, LB, RB,
        DpadUp, DpadDown, DpadLeft, DpadRight,
        Start, Back,
        RightStickUp, RightStickDown, RightStickLeft, RightStickRight,
        LeftStickClick, RightStickClick,
        Count
    };
    constexpr size_t kControls = size_t(Control::Count);

    enum class Role : uint8_t { Button, LeftTrigger, RightTrigger, AxisNeg, AxisPos };
    enum class Axis : uint8_t { LX, LY, RX, RY, Count };

    // XInput's button bits, as the game reads them (xbox.h's
    // XAMINPUT_GAMEPAD_*; input.cpp asserts they agree). Literals here so
    // this header needs no kernel header.
    namespace button
    {
        constexpr uint16_t DpadUp = 0x0001, DpadDown = 0x0002, DpadLeft = 0x0004, DpadRight = 0x0008;
        constexpr uint16_t Start = 0x0010, Back = 0x0020, LeftThumb = 0x0040, RightThumb = 0x0080;
        constexpr uint16_t LeftShoulder = 0x0100, RightShoulder = 0x0200;
        constexpr uint16_t A = 0x1000, B = 0x2000, X = 0x4000, Y = 0x8000;
    }

    struct ControlInfo
    {
        Control control;
        Role role;
        uint16_t button = 0;   // Role::Button
        Axis axis = Axis::LX;  // Role::AxisNeg, AxisPos
        const char* label;     // badge label ("RT", "A", "L-Stick Left", ...)
    };

    constexpr ControlInfo kControlTable[kControls] = {
        { Control::RightTrigger, Role::RightTrigger, 0, Axis::LX, "RT" },
        { Control::LeftTrigger, Role::LeftTrigger, 0, Axis::LX, "LT" },
        { Control::LeftStickLeft, Role::AxisNeg, 0, Axis::LX, "L-Stick Left" },
        { Control::LeftStickRight, Role::AxisPos, 0, Axis::LX, "L-Stick Right" },
        { Control::LeftStickUp, Role::AxisPos, 0, Axis::LY, "L-Stick Up" },
        { Control::LeftStickDown, Role::AxisNeg, 0, Axis::LY, "L-Stick Down" },
        { Control::A, Role::Button, button::A, Axis::LX, "A" },
        { Control::B, Role::Button, button::B, Axis::LX, "B" },
        { Control::X, Role::Button, button::X, Axis::LX, "X" },
        { Control::Y, Role::Button, button::Y, Axis::LX, "Y" },
        { Control::LB, Role::Button, button::LeftShoulder, Axis::LX, "LB" },
        { Control::RB, Role::Button, button::RightShoulder, Axis::LX, "RB" },
        { Control::DpadUp, Role::Button, button::DpadUp, Axis::LX, "D-pad Up" },
        { Control::DpadDown, Role::Button, button::DpadDown, Axis::LX, "D-pad Down" },
        { Control::DpadLeft, Role::Button, button::DpadLeft, Axis::LX, "D-pad Left" },
        { Control::DpadRight, Role::Button, button::DpadRight, Axis::LX, "D-pad Right" },
        { Control::Start, Role::Button, button::Start, Axis::LX, "Start" },
        { Control::Back, Role::Button, button::Back, Axis::LX, "Back" },
        { Control::RightStickUp, Role::AxisPos, 0, Axis::RY, "R-Stick Up" },
        { Control::RightStickDown, Role::AxisNeg, 0, Axis::RY, "R-Stick Down" },
        { Control::RightStickLeft, Role::AxisNeg, 0, Axis::RX, "R-Stick Left" },
        { Control::RightStickRight, Role::AxisPos, 0, Axis::RX, "R-Stick Right" },
        { Control::LeftStickClick, Role::Button, button::LeftThumb, Axis::LX, "L-Stick Click" },
        { Control::RightStickClick, Role::Button, button::RightThumb, Axis::LX, "R-Stick Click" },
    };

    consteval bool ControlsInOrder()
    {
        for (size_t i = 0; i < kControls; i++)
            if (size_t(kControlTable[i].control) != i)
                return false;
        return true;
    }
    static_assert(ControlsInOrder(), "one ControlInfo per Control, in Control order");

    constexpr const ControlInfo& Info(Control c)
    {
        return kControlTable[size_t(c)];
    }

    // What held keyboard inputs amount to as an Xbox 360 pad state.
    struct Resolved
    {
        uint16_t buttons = 0;
        bool leftTrigger = false, rightTrigger = false;  // a trigger key is down: that trigger at full
        bool axisSet[size_t(Axis::Count)] = {};          // either key of the axis is down: the keyboard has the axis
        float axis[size_t(Axis::Count)] = {};            // +1, 0 (both keys) or -1 while set; up is positive, as XInput has it

        constexpr bool Any() const
        {
            return buttons || leftTrigger || rightTrigger ||
                axisSet[0] || axisSet[1] || axisSet[2] || axisSet[3];
        }
    };

    constexpr void Apply(Resolved& r, Control c)
    {
        if (size_t(c) >= kControls)
            return;
        const ControlInfo& info = kControlTable[size_t(c)];
        switch (info.role)
        {
        case Role::Button:
            r.buttons |= info.button;
            break;
        case Role::LeftTrigger:
            r.leftTrigger = true;
            break;
        case Role::RightTrigger:
            r.rightTrigger = true;
            break;
        case Role::AxisNeg:
            r.axisSet[size_t(info.axis)] = true;
            r.axis[size_t(info.axis)] -= 1.0f;
            break;
        case Role::AxisPos:
            r.axisSet[size_t(info.axis)] = true;
            r.axis[size_t(info.axis)] += 1.0f;
            break;
        }
    }

    // pressed[i]: either key bound to Control(i) is down. Buttons OR in; an axis
    // is its positive key minus its negative one, and belongs to the
    // keyboard while either is held (both held: centred).
    constexpr Resolved Resolve(std::span<const bool, kControls> pressed)
    {
        Resolved r;
        for (size_t i = 0; i < kControls; i++)
            if (pressed[i])
                Apply(r, Control(i));
        for (float& v : r.axis)
            v = std::clamp(v, -1.0f, 1.0f);
        return r;
    }

    // Combines two Resolved states (ORs buttons/triggers; sums and clamps active axes).
    constexpr Resolved Merge(Resolved a, Resolved b)
    {
        a.buttons |= b.buttons;
        a.leftTrigger |= b.leftTrigger;
        a.rightTrigger |= b.rightTrigger;
        for (size_t i = 0; i < size_t(Axis::Count); i++)
            if (b.axisSet[i])
            {
                a.axisSet[i] = true;
                a.axis[i] = std::clamp(a.axis[i] + b.axis[i], -1.0f, 1.0f);
            }
        return a;
    }
}

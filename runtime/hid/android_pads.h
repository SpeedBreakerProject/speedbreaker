// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Controllers on Android that SDL (3.4.16) lists without a layout, or with
// one that lacks the triggers; apart from SDL so tests/android_pads_test.cpp
// can check it alone; header only. hid/input.cpp keeps the SDL side.
//
// On Android SDL makes a controller's layout from what the device says it
// has (SDL_gamepad.c, SDL_CreateMappingForAndroidGamepad), with two gaps:
//   - One of Nintendo's USB ids that isn't a Joy-Con gets none, and SDL's
//     own list knows the Switch Pro Controller with exactly two sticks and
//     no trigger axes (which buttons it has doesn't matter: SDL tries again
//     without them). So a controller that calls itself a Pro Controller but
//     says it has an axis more or less isn't a gamepad to SDL. Nobody opens
//     it then, and SDL hands its buttons on as keys: A as Return, B as
//     Escape, the others as nothing, the sticks not at all.
//   - Triggers count only as axes. A controller whose L2 and R2 are plain
//     buttons gets a layout without triggers, so no gas and no brake.
// A device needs A, B, X and Y and a stick to be given a layout here: a TV
// remote or a keyboard stays what it is.
#pragma once
#include <cstdint>
#include <string>

namespace hid::android_pads
{
    // What SDL keeps of an Android device in the last four bytes of its GUID
    // (SDL_sysjoystick.c, Android_AddJoystick), little-endian: the buttons
    // it says it has, by SDL's numbers (0-3 A B X Y, 4 Back, 5 Guide, 6
    // Start, 7/8 stick clicks, 9/10 LB RB, 11-14 the D-pad, also when it is
    // a hat, 15 L2; R2 is number 16 and no longer fits), and its axes in
    // pairs (0x03 the left stick, 0x0C the right one, 0x30 the triggers).
    struct Parts
    {
        uint16_t buttons = 0;
        uint16_t axes = 0;
    };

    inline Parts PartsOf(const uint8_t (&guid)[16])
    {
        return { uint16_t(guid[12] | guid[13] << 8), uint16_t(guid[14] | guid[15] << 8) };
    }

    inline constexpr uint16_t kFace = 0x000F, kL2 = 0x8000, kLeftStick = 0x0003, kRightStick = 0x000C, kTriggers = 0x0030;

    // A controller, by what it has.
    inline bool IsController(Parts p)
    {
        return (p.buttons & kFace) == kFace && (p.axes & kLeftStick) == kLeftStick;
    }

    // The triggers as buttons 15 and 16, for a controller without trigger
    // axes whose L2 is a button (as SDL's own Pro Controller entry has them).
    inline std::string TriggerButtons(Parts p)
    {
        return (p.buttons & kL2) && !(p.axes & kTriggers) ? "lefttrigger:b15,righttrigger:b16," : "";
    }

    // The layout for a device SDL has none for; empty: leave it alone. The
    // same as SDL makes from the same parts for any other maker's
    // controller, plus TriggerButtons. `name` is only for SDL's own lists.
    inline std::string LayoutFor(Parts p, std::string name)
    {
        if (!IsController(p))
            return {};
        for (char& c : name)
            if (c == ',')  // (SDL's separator)
                c = ' ';
        std::string s = "none," + (name.empty() ? std::string("*") : name) + ",a:b0,b:b1,x:b2,y:b3,";
        static constexpr struct { int button; const char* text; } kButtons[] = {
            { 4, "back:b4," }, { 5, "guide:b5," }, { 6, "start:b6," }, { 7, "leftstick:b7," }, { 8, "rightstick:b8," },
            { 9, "leftshoulder:b9," }, { 10, "rightshoulder:b10," }, { 11, "dpup:b11," }, { 12, "dpdown:b12," },
            { 13, "dpleft:b13," }, { 14, "dpright:b14," },
        };
        for (auto& [button, text] : kButtons)
            if (p.buttons & (1 << button))
                s += text;
        s += "leftx:a0,lefty:a1,";
        if ((p.axes & kRightStick) == kRightStick)
            s += "rightx:a2,righty:a3,";
        if ((p.axes & kTriggers) == kTriggers)
            s += "lefttrigger:a4,righttrigger:a5,";
        return s + TriggerButtons(p);
    }

    // SDL's own layout for a controller with the triggers added; empty: it
    // has them, or the controller has none to add. A layout without Start or
    // sticks (half a Joy-Con pair) is left alone.
    inline std::string WithTriggers(const std::string& layout, Parts p)
    {
        const std::string add = TriggerButtons(p);
        if (add.empty() || !IsController(p) || layout.empty() || layout.find(",lefttrigger:") != std::string::npos ||
            layout.find(",righttrigger:") != std::string::npos || layout.find(":b15") != std::string::npos ||
            layout.find(":b16") != std::string::npos || layout.find(",leftx:") == std::string::npos)
            return {};
        return layout + (layout.back() == ',' ? "" : ",") + add;
    }
}

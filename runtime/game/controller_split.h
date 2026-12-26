// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Per-map context routing and split/merge helpers for sub_8239DB08:
//   - Physical controllers and steering wheels follow the game's maps (or a
//     Settings > Controls > Controller layout from game/controller_layout.h).
//   - Keyboard operations (game/controller_keys.h) resolve per map context
//     (Driving, HUD, or Menus) against the active collection hash at holder +
//     628 and merge cleanly with BasePad without leaking keys across contexts.
//
// Header only, SDL-free and guest-free: tests/controller_split_test.cpp checks
// the rules.
#pragma once
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <span>

#include <game/controller_hash.h>
#include <hid/input_sources.h>

namespace game::controller::split
{
    // The device's inputs, by the names in the game's input table (USA
    // 0x820619D8; the device keeps each one's lookup2 key, hash::Key32).
    enum class Part : uint8_t { Axis, Button, LeftTrigger, RightTrigger };

    struct DeviceInput
    {
        const char* name;
        Part part;
        uint16_t bit = 0;      // Part::Button: XInput's bit
        uint8_t axis = 0;      // Part::Axis: LX, LY, RX, RY
        bool positive = false; // Part::Axis: true for +axis, false for -axis
    };

    inline constexpr DeviceInput kDeviceInputs[] = {
        { "ALX_L", Part::Axis, 0, 0, false }, { "ALX_R", Part::Axis, 0, 0, true },
        { "ALY_D", Part::Axis, 0, 1, false }, { "ALY_U", Part::Axis, 0, 1, true },
        { "ARX_L", Part::Axis, 0, 2, false }, { "ARX_R", Part::Axis, 0, 2, true },
        { "ARY_D", Part::Axis, 0, 3, false }, { "ARY_U", Part::Axis, 0, 3, true },
        { "DUp", Part::Button, 0x0001 }, { "DDown", Part::Button, 0x0002 },
        { "DLeft", Part::Button, 0x0004 }, { "DRight", Part::Button, 0x0008 },
        { "Start", Part::Button, 0x0010 }, { "Back", Part::Button, 0x0020 },
        { "LThumb", Part::Button, 0x0040 }, { "RThumb", Part::Button, 0x0080 },
        { "A", Part::Button, 0x1000 }, { "B", Part::Button, 0x2000 },
        { "X", Part::Button, 0x4000 }, { "Y", Part::Button, 0x8000 },
        { "Black", Part::Button, 0x0100 }, { "White", Part::Button, 0x0200 },
        { "L", Part::LeftTrigger }, { "R", Part::RightTrigger },
    };
    inline constexpr size_t kDeviceInputCount = std::size(kDeviceInputs);

    // The device input with that key; null: none we know.
    constexpr const DeviceInput* Find(uint32_t key)
    {
        for (const DeviceInput& in : kDeviceInputs)
            if (hash::Key32(in.name) == key)
                return &in;
        return nullptr;
    }

    // Whether the resolved keyboard state for this context holds `in`.
    constexpr bool KeyboardHolds(const hid::keymap::Resolved& key, const DeviceInput* in)
    {
        if (!in)
            return false;
        switch (in->part)
        {
        case Part::Axis: return key.axisSet[in->axis];
        case Part::Button: return (key.buttons & in->bit) != 0;
        case Part::LeftTrigger: return key.leftTrigger;
        case Part::RightTrigger: return key.rightTrigger;
        }
        return false;
    }

    // Value (0..1) of one Xbox 360 device input when combining non-keyboard
    // sources (`base`) with one context's resolved keyboard state (`key`).
    // Keyboard axes/triggers override the controller while held; buttons OR in.
    constexpr float DeviceInputValue(
        const DeviceInput* in, const hid::BasePad& base, const hid::keymap::Resolved& key, float fallback = 0.0f)
    {
        if (!in)
            return fallback;
        switch (in->part)
        {
        case Part::Button:
            return ((base.buttons & in->bit) || (key.buttons & in->bit)) ? 1.0f : 0.0f;
        case Part::LeftTrigger:
            return key.leftTrigger ? 1.0f : std::clamp(base.lt, 0.0f, 1.0f);
        case Part::RightTrigger:
            return key.rightTrigger ? 1.0f : std::clamp(base.rt, 0.0f, 1.0f);
        case Part::Axis:
        {
            const float v = key.axisSet[in->axis] ? key.axis[in->axis] : base.axes[in->axis];
            return std::clamp(in->positive ? v : -v, 0.0f, 1.0f);
        }
        }
        return fallback;
    }

    // Physical controller's part when splitting against a remapped layout (`holder`).
    // While a steering wheel is active, the wheel reads via `own` instead.
    constexpr float ControllerValue(
        float deviceFallback, const hid::Sources& src, const hid::keymap::Resolved& key, const DeviceInput* in)
    {
        if (src.wheel)
            return 0.0f;
        if (!in)
            return deviceFallback;
        if ((in->part == Part::Axis || in->part == Part::LeftTrigger || in->part == Part::RightTrigger) &&
            KeyboardHolds(key, in))
            return 0.0f;
        return DeviceInputValue(in, src.base, hid::keymap::Resolved{}, deviceFallback);
    }

    // Wheel + context keyboard part when splitting against a remapped layout (`own`).
    constexpr float KeyboardAndWheelValue(
        float /*deviceFallback*/, const hid::Sources& src, const hid::keymap::Resolved& key, const DeviceInput* in)
    {
        const hid::BasePad wheelBase = src.wheel ? src.base : hid::BasePad{};
        return DeviceInputValue(in, wheelBase, key, 0.0f);
    }

    // Whether player 1 needs per-map split/merge (`holder` + `own`) on `layoutMap`.
    constexpr bool NeedsSplitMerge(bool layoutMap, uint32_t port, bool wheel, bool contextHasKey)
    {
        return layoutMap && port == 0 && (wheel || contextHasKey);
    }

    // One entry of an input map after sub_8239DB08 has read it.
    struct Entry
    {
        int32_t action;
        float value;
    };

    // Merges `own`'s action values into `layout` (the larger wins per action,
    // first entry for each action in `layout`). Returns unmerged count.
    constexpr size_t Merge(std::span<Entry> layout, std::span<const Entry> own)
    {
        size_t lost = 0;
        for (const Entry& o : own)
        {
            if (o.value == 0.0f)
                continue;
            Entry* target = nullptr;
            for (Entry& l : layout)
                if (l.action == o.action)
                {
                    target = &l;
                    break;
                }
            if (target)
                target->value = std::max(target->value, o.value);
            else
                lost++;
        }
        return lost;
    }
}

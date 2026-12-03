// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Controls > Controller (GitHub #27): the keyboard and a wheel
// keep the game's own bindings while a controller layout is in use. Header
// only, SDL-free and guest-free: game/controller_remap.cpp applies it where
// the game reads an input map's values (sub_8239DB08), and
// tests/controller_split_test.cpp checks the rules.
//
// The keyboard and a wheel press the virtual controller's buttons, triggers
// and stick (hid/input.cpp), and the game reads one state per player. The
// game turns it into its device's inputs (one value each, 0..1: the
// buttons, the triggers, each stick axis as two halves), and each input map
// reads those values into its entries (one per binding: an action and an
// input). With a layout, player 1's maps are built with it
// (controller_remap.cpp); for each read of one of them:
//   - the controller's part: the device's values with what the keyboard or
//     the wheel holds taken out (ControllerValue), read by the layout's map;
//   - the keyboard's and wheel's part: only what they hold (KeyboardValue),
//     read by the map the game builds itself for that player (its own
//     bindings, for whichever Control Type the player has: what the
//     keyboard and the wheel do with the page untouched);
//   - each action of the game's own map gives its value to the layout map's
//     first entry for that action (Merge): the larger of the two counts.
// Both at once: a button the keyboard and the controller both hold counts
// for both, each with its own meaning (with #27's layout, the controller's B
// is Speedbreaker and the keyboard's B, Backspace, Nitrous). A trigger or a
// stick axis a key holds is the key's while it is held, as the merge has
// always had it (the key replaces the controller's value there: input.cpp),
// so the controller's action on that trigger or axis reads 0 meanwhile. A
// wheel playing has the whole state (the controller isn't read then), so
// everything goes by the game's own map.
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
        uint16_t bit = 0;  // Part::Button: XInput's bit
        uint8_t axis = 0;  // Part::Axis: LX, LY, RX, RY (both halves)
    };

    constexpr DeviceInput kDeviceInputs[] = {
        { "ALX_L", Part::Axis, 0, 0 }, { "ALX_R", Part::Axis, 0, 0 }, { "ALY_D", Part::Axis, 0, 1 }, { "ALY_U", Part::Axis, 0, 1 },
        { "ARX_L", Part::Axis, 0, 2 }, { "ARX_R", Part::Axis, 0, 2 }, { "ARY_D", Part::Axis, 0, 3 }, { "ARY_U", Part::Axis, 0, 3 },
        { "DUp", Part::Button, 0x0001 }, { "DDown", Part::Button, 0x0002 }, { "DLeft", Part::Button, 0x0004 },
        { "DRight", Part::Button, 0x0008 }, { "Start", Part::Button, 0x0010 }, { "Back", Part::Button, 0x0020 },
        { "LThumb", Part::Button, 0x0040 }, { "RThumb", Part::Button, 0x0080 },
        { "A", Part::Button, 0x1000 }, { "B", Part::Button, 0x2000 }, { "X", Part::Button, 0x4000 }, { "Y", Part::Button, 0x8000 },
        { "Black", Part::Button, 0x0100 }, { "White", Part::Button, 0x0200 },
        { "L", Part::LeftTrigger }, { "R", Part::RightTrigger },
    };
    constexpr size_t kDeviceInputCount = std::size(kDeviceInputs);

    // The device input with that key; null: none we know (the controller's).
    constexpr const DeviceInput* Find(uint32_t key)
    {
        for (const DeviceInput& in : kDeviceInputs)
            if (hash::Key32(in.name) == key)
                return &in;
        return nullptr;
    }

    // The keyboard (or the wheel) holds this input in the state the game read.
    constexpr bool KeyboardHolds(const hid::Sources& s, const DeviceInput* in)
    {
        if (s.wheel)
            return true;
        if (!in)
            return false;
        switch (in->part)
        {
        case Part::Axis: return (s.keyAxes >> in->axis) & 1;
        case Part::Button: return (s.keyButtons & in->bit) != 0;
        case Part::LeftTrigger: return s.keyLeftTrigger;
        case Part::RightTrigger: return s.keyRightTrigger;
        }
        return false;
    }

    // The input's value with only the controller's part: as the game read it
    // where the keyboard holds nothing; a button both hold, the controller's
    // press (the same value); a trigger or an axis a key holds, 0.
    constexpr float ControllerValue(float merged, const hid::Sources& s, const DeviceInput* in)
    {
        if (!KeyboardHolds(s, in))
            return merged;
        if (!s.wheel && in && in->part == Part::Button && (s.padButtons & in->bit))
            return merged;
        return 0.0f;
    }

    // ...and with only the keyboard's and the wheel's.
    constexpr float KeyboardValue(float merged, const hid::Sources& s, const DeviceInput* in)
    {
        return KeyboardHolds(s, in) ? merged : 0.0f;
    }

    // Whether a read of an input map takes the split: a map built with a
    // layout of ours (none ever this run: never), read from player 1's
    // device (XInput user 0: the keyboard and a wheel are player 1's), while
    // the keyboard or a wheel holds something (else the state is the
    // controller's alone, and the layout's map reads it as it is).
    constexpr bool Wanted(bool everActive, bool layoutMap, uint32_t port, const hid::Sources& s)
    {
        return everActive && layoutMap && port == 0 && s.Any();
    }

    // An input map's entry as the split sees it: its action (the game's
    // action number) and its value this frame.
    struct Entry
    {
        int32_t action;
        float value;
    };

    // Each entry of the game's own map gives its value to the layout map's
    // first entry for the same action, where the larger counts. Returns how
    // many of the own map's entries with a value (> 0) found no entry for
    // their action (the layout's maps bind every action the game's own do:
    // 0 expected).
    inline size_t Merge(std::span<Entry> layout, std::span<const Entry> own)
    {
        size_t lost = 0;
        for (const Entry& o : own)
        {
            auto it = std::find_if(layout.begin(), layout.end(), [&](const Entry& e) { return e.action == o.action; });
            if (it == layout.end())
            {
                lost += o.value > 0.0f;
                continue;
            }
            it->value = std::max(it->value, o.value);
        }
        return lost;
    }
}

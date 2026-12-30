// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Player 1's inputs separated by source: `base` holds the physical gamepad /
// wheel / script state without keyboard keys, `wheel` marks whether a steering
// wheel owns `base`, and `keys` holds the currently held, unlatched keyboard
// scancodes (USB HID usages < 512). Game-side routing resolves `keys` for each
// input map without putting game-specific actions inside hid/.
//
// Header only and SDL-free so tests can use it directly.
#pragma once
#include <hid/key_map.h>

#include <cstddef>
#include <cstdint>

namespace hid
{
    struct KeyMask
    {
        static constexpr size_t kMaxScancodes = 512;
        uint64_t words[kMaxScancodes / 64] = {};

        constexpr bool Down(uint16_t code) const
        {
            return code > 0 && code < kMaxScancodes && ((words[code >> 6] >> (code & 63)) & 1u) != 0;
        }

        constexpr void Set(uint16_t code)
        {
            if (code > 0 && code < kMaxScancodes)
                words[code >> 6] |= uint64_t(1) << (code & 63);
        }

        constexpr void Clear(uint16_t code)
        {
            if (code > 0 && code < kMaxScancodes)
                words[code >> 6] &= ~(uint64_t(1) << (code & 63));
        }

        constexpr bool Any() const
        {
            for (uint64_t w : words)
                if (w)
                    return true;
            return false;
        }
    };

    struct BasePad
    {
        uint16_t buttons = 0;
        float lt = 0.0f;
        float rt = 0.0f;
        float axes[size_t(keymap::Axis::Count)] = {};  // LX, LY, RX, RY in -1..1 (right/up positive)
    };

    struct Sources
    {
        BasePad base;
        bool wheel = false;  // a wheel is playing: `base` is the wheel's whole state
        KeyMask keys;        // held keyboard scancodes with post-menu latch applied
        KeyMask rawKeys;     // all held keyboard scancodes while not in SpeedBreaker's menu
        bool anyKey = false;

        constexpr bool Any() const { return wheel || anyKey; }
    };
}

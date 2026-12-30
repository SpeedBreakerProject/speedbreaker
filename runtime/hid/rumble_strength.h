// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Input > Vibration Strength (header only; tests/rumble_strength_test.cpp):
// both motors at a share of what the game asks for, a straight
// multiplication so each effect keeps its place against the others (a crash
// still well above the road's buzz). No floor for motors that don't start
// at a low speed: one would make the lightest effects stronger than asked,
// against the point of turning it down. And Test Vibration's pulse.
#pragma once
#include <algorithm>
#include <cstdint>

namespace hid::rumble
{
    // `speed` (0..65535) at `percent` (clamped to 0..100), rounded; 100: as asked.
    inline uint16_t Scale(uint16_t speed, int percent)
    {
        percent = std::clamp(percent, 0, 100);
        return uint16_t((uint32_t(speed) * uint32_t(percent) + 50) / 100);
    }

    // Test Vibration: what a hard knock in a race asks for, both motors, for
    // this long; scaled like the game's.
    inline constexpr uint16_t kTestLow = 0xFFFF, kTestHigh = 0xC000;
    inline constexpr uint32_t kTestMs = 700;

    // Two pulses can meet between input updates. A new deadline then needs
    // a fresh motor request even though both updates saw an active test.
    inline bool UpdateTest(uint64_t now, uint64_t deadline, uint64_t& activeUntil)
    {
        const uint64_t next = now < deadline ? deadline : 0;
        if (next == activeUntil)
            return false;
        activeUntil = next;
        return true;
    }
}

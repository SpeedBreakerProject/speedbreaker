// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Which parts of player 1's controller state (XInput user 0, as the game
// reads it) came from the keyboard or a steering wheel rather than from the
// controller. hid/input.cpp merges them into one state, as the game has
// always had it; game/controller_split.h uses this to give the keyboard's
// and the wheel's presses the game's own bindings while a controller layout
// of Settings > Controls > Controller is in use (GitHub #27). Header only,
// SDL-free.
#pragma once
#include <cstdint>

namespace hid
{
    struct Sources
    {
        uint16_t keyButtons = 0;      // XInput button bits a key holds
        bool keyLeftTrigger = false;  // a key holds the trigger (at full: the controller's value is replaced)
        bool keyRightTrigger = false;
        uint8_t keyAxes = 0;          // bit n: a key holds stick axis n (LX, LY, RX, RY; the controller's value is replaced)
        bool wheel = false;           // a wheel is playing: the whole state is the wheel's (and the keyboard's)
        uint16_t padButtons = 0;      // the controller's own buttons (with NFSMW_INPUT_SCRIPT's taps)

        constexpr bool Any() const { return wheel || keyButtons || keyLeftTrigger || keyRightTrigger || keyAxes; }
    };
}

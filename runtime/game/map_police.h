// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The World Map's police cars flash at the Xbox 360's pace at any frame rate
// (game/map_police.cpp hooks the game; tests/map_police_test.cpp checks this
// header alone).
//
// The World Map (game/map_cursor.h) keeps an icon for every police car about.
// Its step (sub_82251B20, once a frame for each while the map is open) sets
// the icon's colour from a counter at +56 and counts on, 1 to 8 over and
// over: 1 and 2 blue, 3 and 4 light grey, 5 and 6 red, 7 and 8 light grey.
// The 360 runs the game at 30 fps, so a turn took 0.27 s there; at
// SpeedBreaker's 60 there are twice the frames and it took 0.13 s. (The icon
// for a goal, sub_82251BB0, pulses by the game's clock and needs nothing.)
//
// The fix keeps the game's code and colours and lets the counter go on only
// with every frame of the 360's: the frames' game time (game/frame_time.h)
// adds up, and each 2/60 s of it is one step, at most one a frame (as the
// 360's own slow frames). At Frame Rate 30 that is every frame: nothing
// changes. All icons of a frame step together or not at all.
#pragma once
#include "map_cursor.h"

namespace game::map_police
{
    // The icon (r3): a byte that says it is hidden, and its counter.
    constexpr uint32_t kHidden = 52, kCount = 56;
    constexpr int kTurn = 8;

    // Whether the frame under way is one the 360 would have drawn. `clockMs`
    // is game::FrameClockMs, which moves once a frame, `frameMs`
    // game::CurrentFrameMs. The same answer for every icon of a frame.
    class Pace
    {
    public:
        bool Steps(double clockMs, double frameMs)
        {
            if (clockMs == m_clock)
                return m_steps;
            m_clock = clockMs;
            m_owed += map_cursor::StepScale(frameMs);
            m_steps = m_owed >= 1.0 - 1e-6;
            if (m_steps)
                m_owed = m_owed > 1.0 ? m_owed - 1.0 : 0.0;
            return m_steps;
        }

    private:
        double m_clock = -1.0, m_owed = 0.0;
        bool m_steps = true;
    };
}

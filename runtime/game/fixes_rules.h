// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Settings > Fixes (game/fixes.cpp): the decisions of some of its rows, kept
// apart from the game's memory so tests/fixes_rows_test.cpp can check them.
// Header only, no guest addresses (those stay in fixes.cpp, where
// runtime/region/hook_addresses.py finds them for the PAL tables).
#pragma once
#include <cstdint>
#include <cstring>

namespace fixes::rules
{
    // Fix Timebug: one of the game's float clocks, counted in double. `now`
    // is what the game has just made of it, its last value plus `step` in
    // float; the answer is what it should read instead. Not our last value
    // plus the step: the game set the clock (a world's start), count on from
    // there.
    struct ExactClock
    {
        double exact = 0.0;
        float written = 0.0f;

        float Stepped(float now, double step)
        {
            exact = now == written + float(step) ? exact + step : double(now);
            written = float(exact);
            return written;
        }
    };

    // Fix Speed Camera Signs: two of the 39 signs over the milestones' speed
    // cameras hang where nobody sees them, by the game's own data. x, y and
    // was are the sign's place in its record (y is the world's -x), road the
    // height the game's own ground query finds there (the only one), plus the
    // 0.1 m the signs beside them stand above theirs. Anything else stays.
    struct LostSign
    {
        float x, y, was, road;
    };
    constexpr uint32_t kSpeedCameraSign = 13;  // the record's type
    constexpr LostSign kLostSigns[] = {
        { 1890.6f, 1913.6f, 142.4f, 149.7f },  // Blacklist 7: 7 m under the street by Diggy's Donuts
        { 3635.9f, 703.2f, -2.3f, -10.8f },    // Blacklist 8: 9 m over the road, above a tunnel's ceiling
    };

    constexpr float SignHeight(uint32_t type, float x, float y, float height)
    {
        const auto within = [](float a, float b) { return a - b < 0.5f && b - a < 0.5f; };
        if (type == kSpeedCameraSign)
            for (const LostSign& s : kLostSigns)
                if (within(x, s.x) && within(y, s.y) && within(height, s.was))
                    return s.road;
        return height;
    }

    // Mirror in Chase Cams: the player's camera setting is 0 (bumper), 1
    // (hood), 2 or 3 (the two chase cameras). Hidden takes the rear-view
    // mirror out of the chase cameras only.
    constexpr uint32_t kFirstChaseCamera = 2;

    constexpr bool HideMirror(bool hiddenChosen, uint32_t camera)
    {
        return hiddenChosen && camera >= kFirstChaseCamera;
    }

    // Percent Complete in 1-Lap Races: the race progress text (sub_8229FDD8)
    // takes the branch a Sprint takes (the COMPLETE % meter) in a race (race
    // type not 0) of exactly one lap; every other race keeps LAP x/y.
    constexpr bool PercentInsteadOfLap(uint32_t raceType, uint32_t laps)
    {
        return raceType != 0 && laps == 1;
    }

    // Skip EA Trax In-Game: the HUD action handler's actions (its switch, r11;
    // remappable in Settings > Controls > Driving & HUD).
    constexpr uint32_t kActionNone = 0;
    constexpr uint32_t kActionEngage = 0x2E;   // Enter Shop / Engage Event (default D-pad/L-Stick Up); in a race, standings
    constexpr uint32_t kActionPadDown = 0x30;  // Blacklist (default D-pad/L-Stick Down)
    constexpr uint32_t kActionNextSong = 0x33; // Next Song (default L-Stick Click)

    struct TraxChoice
    {
        uint32_t action;  // what the handler does instead
        bool nextSong;    // and whether the next song plays
    };

    // With the row on:
    //   - in a race: Engage Event skips to the next song (outside pursuits,
    //     where the game blocks Engage) and Blacklist takes the standings;
    //   - in both free roam and races: Next Song (0x33, which sub_822A9798
    //     normally drops because it is > 0x31) skips to the next song;
    //   - Engage / Blacklist in free roam, everything else, or row off:
    //     action untouched.
    constexpr TraxChoice TraxSkip(bool on, uint32_t action, bool inRace, bool inPursuit)
    {
        if (!on)
            return { action, false };
        if (action == kActionNextSong)
            return { kActionNone, true };
        if (!inRace || (action != kActionEngage && action != kActionPadDown))
            return { action, false };
        if (action == kActionPadDown)
            return { kActionEngage, false };
        return { kActionNone, !inPursuit };
    }

    // Intro Videos and the boot sequence's next screen (sub_822B8458): a
    // late movie-finished signal, which a skipped intro makes likely, can
    // call it after the game deleted the sequence (r3 = 0), and the original
    // writes through r3. With Intro Videos at Original the original always
    // runs, as before; otherwise not when r3 is 0.
    constexpr bool BootNextScreenOriginal(bool introVideosOriginal, uint32_t r3)
    {
        return introVideosOriginal || r3 != 0;
    }

    // Unlock All Content, a developer switch (NFSMW_FIX_UNLOCK_ALL, no menu
    // row): on when set to anything but "" or "0", as NFSMW_MODS_UNLISTED.
    inline bool EnvOn(const char* value)
    {
        return value && *value && std::strcmp(value, "0") != 0;
    }
}

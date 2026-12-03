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

    // Skip EA Trax In-Game: the HUD action handler's actions (its switch, r11).
    constexpr uint32_t kActionNone = 0;
    constexpr uint32_t kActionEngage = 0x2E;   // D-pad Up: Engage Event; in a race, the standings
    constexpr uint32_t kActionPadDown = 0x30;  // D-pad Down

    struct TraxChoice
    {
        uint32_t action;  // what the handler does instead
        bool nextSong;    // and whether the next song plays
    };

    // In a race, with the row on: D-pad Up plays the next song (not during a
    // pursuit, where the game blocks Engage) and does nothing else; D-pad
    // Down does what D-pad Up did (the standings). Anything else, anywhere
    // else (free roam, pursuits in free roam), or with the row off: the
    // action as it was.
    constexpr TraxChoice TraxSkip(bool on, uint32_t action, bool inRace, bool inPursuit)
    {
        if (!on || !inRace || (action != kActionEngage && action != kActionPadDown))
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

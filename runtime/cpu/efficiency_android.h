// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Android's row of cpu/efficiency_choice.h's defaults, kept apart so that no
// other system compiles anything new: cpu/efficiency.cpp includes this under
// __ANDROID__ only, where the machine is Other (no defaults) and these are
// added after Choose when NFSMW_EFFICIENCY is unset or starts with "+" (so
// "0", "1" and a list of names still mean exactly what they say). Header only
// and free of the environment, so tests/efficiency_choice_test.cpp checks it
// on every system.
//   - d3dsync, regmemsync and yieldsync: PR #93's blocking waits without
//     cpsync (the Pixel 7 Pro's matched A/B, v0.2.9, 150 s scripted race at
//     Frame Rate 60 from 35 C, 112-136 s). With backoff.cpp's Android change
//     (no second of yields after a late sleep; not a switch) they ran 38.4
//     and 35.9 fps, the worst frame 29-34 ms, no guard stalls, 25-29 late
//     frames in a thousand; v0.2.9 as it came 23.6-26.6 fps; the change alone
//     34.9-38.1 fps but 71 late frames a thousand; these three without it
//     37.9-38.6 fps, 38-48 late a thousand; #71's four and all eight 32-36
//     fps. cpsync is left off: on Mali it put a write-watch stall on
//     every frame (10-20 ms), with or without the rest. cpspin works on
//     Android now (gpu/command_processor.cpp) but was not measured alone, so
//     it is not in the row; gpuwait does nothing beside d3dsync; lateguard
//     has nothing to guard after backoff.cpp's change.
#pragma once
#include "efficiency_choice.h"

namespace efficiency
{
    // As NFSMW_EFFICIENCY would name them.
    inline constexpr const char* kAndroidDefaults = "d3dsync,regmemsync,yieldsync";

    // After Choose(setting, Machine::Other, out): Android's defaults, unless
    // `setting` (NFSMW_EFFICIENCY) names the changes outright.
    inline void AddAndroidDefaults(const char* setting, bool out[kChoiceCount])
    {
        if (!setting || setting[0] == '+')
            ParseNames(kAndroidDefaults, out, true);
    }
}

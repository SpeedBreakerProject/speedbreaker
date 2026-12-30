// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Which of cpu/efficiency.h's changes a run starts with: NFSMW_EFFICIENCY when
// it is set ("0" none, "1"/"all" all, else the names listed; "sync" names the
// four of PR #93; a leading "+" adds the names to the machine's defaults),
// otherwise the defaults of the machine the game runs on. Header only and free of the
// environment, so tests/efficiency_choice_test.cpp checks it alone;
// cpu/efficiency.cpp hands it the variable and the machine.
//   - Apple (macOS, iOS): all four (item #71, the iPhone and the Mac), and
//     PR #93's four (the Mac's A/B of 2026-11-25; the iPhone's of 2026-11-27,
//     with PR #93's park storm fixed: no "serious" heat in 33-minute
//     races, against 505.7-852.1 s without them; race CPU energy 1.358 ->
//     0.243 W; the same 60 fps).
//   - A Steam Deck (Linux, video/steam_device.h's DMI names): cpspin and
//     lateguard. gpuwait and sleep0 stay off there: on the Deck gpuwait put
//     ~0.9 ms a frame of the woken waits' work on the command processor in
//     the heaviest city scenes, and sleep0 made a one-frame main-menu hitch
//     come in 7 of 9 runs against 12 of 34 (#71).
//   - The Steam Machine (Linux, DMI "Valve" / "Fremont"): cpspin, sleep0 and
//     lateguard. gpuwait stays off there too: it saved no CPU on that machine
//     and put 0.13 ms a frame on the command processor, which limits the
//     heaviest city scenes (#71).
//   - Android: Other here; its own row is cpu/efficiency_android.h's,
//     added on Android only.
//   - Windows: PR #93's four. Its sleeps end on a 1 ms timer at the earliest,
//     so nothing backs off to short ones there (cpu/backoff.h), and two of
//     the game's threads polled flat out all the time; what blocks on an
//     event needs no timer (an Intel UHD 620 laptop, 2026-12-29: 36 fps in a
//     race as before with 17 instead of 41% of the processor, steadier).
//     #71's four sleep (or only shorten a spin that cpsync ends): off.
//   - Anything else (the Steam Frame, other Linux): none, the v0.2.5 waits,
//     until measured there.
//   - PR #93's four (cpsync, d3dsync, regmemsync, yieldsync): on Apple and
//     Windows; off on every other machine until they gain something there
//     (the Steam Machine, 2026-12-29: 1 to 3% less processor work, inside
//     the runs' spread, the same 60 fps). NFSMW_EFFICIENCY names them (a list
//     without them, such as "cpspin,gpuwait,sleep0,lateguard", runs without
//     them).
#pragma once
#include <string_view>

namespace efficiency
{
    // The changes, in cpu/efficiency.h's Change order: item #71's four, then
    // PR #93's (the "sync" group).
    inline constexpr int kChoiceCount = 8;
    inline constexpr const char* kChoiceNames[kChoiceCount] = { "cpspin", "gpuwait", "sleep0", "lateguard",
                                                                "cpsync", "d3dsync", "regmemsync", "yieldsync" };
    inline constexpr int kFirstSync = 4;

    enum class Machine
    {
        Apple,
        SteamDeck,
        SteamMachine,
        Windows,
        Other,
    };

    // "cpspin,gpuwait" -> which are named; "0" none, "1"/"all" all; "sync"
    // the four of PR #93. Names add to what `out` holds when `add`.
    inline void ParseNames(std::string_view v, bool out[kChoiceCount], bool add = false)
    {
        const bool all = v == "1" || v == "all";
        for (int c = 0; c < kChoiceCount; c++)
        {
            out[c] = all || (add && out[c]);
            for (size_t pos = 0; !all && pos <= v.size();)
            {
                size_t comma = v.find(',', pos);
                std::string_view item = v.substr(pos, comma == std::string_view::npos ? std::string_view::npos : comma - pos);
                if (item == kChoiceNames[c] || (item == "sync" && c >= kFirstSync))
                    out[c] = true;
                if (comma == std::string_view::npos)
                    break;
                pos = comma + 1;
            }
        }
    }

    // The machine's own defaults (NFSMW_EFFICIENCY unset).
    inline void Defaults(Machine m, bool out[kChoiceCount])
    {
        for (int c = 0; c < kChoiceCount; c++)
        {
            const std::string_view name = kChoiceNames[c];
            out[c] = m == Machine::Apple || (m == Machine::Windows && c >= kFirstSync) ||
                     (c < kFirstSync && ((m == Machine::SteamDeck && (name == "cpspin" || name == "lateguard")) ||
                                         (m == Machine::SteamMachine && (name == "cpspin" || name == "sleep0" || name == "lateguard"))));
        }
    }

    // A change's state as the [efficiency] line gives it. With
    // NFSMW_GPU_WAIT_BACKOFF=0 D3D's GPU waits spin throughout
    // (debug/d3d_waits.cpp's BackOff): d3dsync does nothing then, and the
    // line says so.
    inline const char* StateText(int c, bool on, bool gpuWaitsSpin)
    {
        if (!on)
            return " off";
        return std::string_view(kChoiceNames[c]) == "d3dsync" && gpuWaitsSpin ? " on (no effect: NFSMW_GPU_WAIT_BACKOFF=0)" : " on";
    }

    // What a run starts with: `setting` is NFSMW_EFFICIENCY (nullptr when unset;
    // "+names": the defaults and those).
    inline void Choose(const char* setting, Machine m, bool out[kChoiceCount])
    {
        if (setting && setting[0] == '+')
        {
            Defaults(m, out);
            ParseNames(setting + 1, out, true);
        }
        else if (setting)
            ParseNames(setting, out);
        else
            Defaults(m, out);
    }
}

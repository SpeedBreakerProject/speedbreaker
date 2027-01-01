#pragma once
// The processor's clock in a Windows bug report (GitHub #57: a laptop held far
// below its clock by a dead battery or a weak adapter looks like a slow game,
// and nothing else in the report shows it). The numbers come from Windows'
// performance counters (report/clock_watch.cpp); this is the line they make.
// For comparison, a healthy laptop on its charger (an i5-10210U, whose base
// clock Windows gives as 0.80 GHz), in a race: 1.38 GHz on average, 1.39 now,
// limit 37%. The graphics need most of the chip's power then, so a low limit
// alone is no fault; a clock well below the base clock is.
#include <format>
#include <string>

namespace clocktext
{
    // Each below 0 when unknown. The performance counters are percent of the
    // base clock (above 100: a turbo clock), the limit percent of the most
    // the processor may do.
    struct Reading
    {
        double baseMHz = -1;
        double session = -1;  // the average since the game started
        double now = -1;      // the average over the last moment
        double limit = -1;
    };

    // "2.61 GHz on average since the start, 2.90 GHz now (base clock 1.90
    // GHz)", and the limit when there is one. "" when nothing is known.
    inline std::string Line(const Reading& r)
    {
        const auto clock = [&](double percent) {
            return r.baseMHz > 0 ? std::format("{:.2f} GHz", r.baseMHz * percent / 100.0 / 1000.0) : std::format("{:.0f}%", percent);
        };
        std::string text;
        if (r.session > 0)
            text += clock(r.session) + " on average since the start";
        if (r.now > 0)
            text += (text.empty() ? "" : ", ") + clock(r.now) + " now";
        if (text.empty())
            return text;
        text += r.baseMHz > 0 ? std::format(" (base clock {:.2f} GHz)", r.baseMHz / 1000.0) : " of the base clock";
        if (r.limit > 0 && r.limit < 99.5)
            text += std::format("; held down to {:.0f}% of what it can do", r.limit);
        return text;
    }
}

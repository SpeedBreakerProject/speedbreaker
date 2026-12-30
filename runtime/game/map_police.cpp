// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See map_police.h.
//
// One function override (the generated functions are weak; no ppc/
// regeneration): sub_82251B20, a police car's icon on the World Map (r3), run
// once a frame. It runs as always; in a frame the 360 wouldn't have drawn its
// counter is put back, so the next frame shows the same colour.
// NFSMW_MAP_POLICE=0 leaves the counter to the game (an A/B switch: twice as
// fast at 60 fps as at 30). NFSMW_MAP_POLICE_LOG=1: one line per icon and
// frame (stderr): the frame clock, the icon, the counter it was drawn with
// and the one it keeps.
#include <stdafx.h>
#include <region/region.h>
#include "map_police.h"
#include "frame_time.h"

#include <kernel/function.h>

#include <mutex>

namespace
{
    using namespace game::map_police;

    const bool s_enabled = [] {
        const char* v = std::getenv("NFSMW_MAP_POLICE");
        const bool on = !(v && v[0] == '0');
        if (!on)
            fprintf(stderr, "[mappolice] NFSMW_MAP_POLICE=0: the World Map's police cars flash by the frame (twice the 360's pace at 60 fps)\n");
        return on;
    }();
    const bool s_log = [] {
        const char* v = std::getenv("NFSMW_MAP_POLICE_LOG");
        return v && v[0] && v[0] != '0';
    }();
    Pace s_pace;  // the main thread's only
}

SB_HOOK(sub_82251B20)
{
    const uint32_t icon = ctx.r3.u32;
    const uint32_t count = PPC_LOAD_U32(icon + kCount);
    const double clockMs = game::FrameClockMs();
    const bool steps = s_pace.Steps(clockMs, game::CurrentFrameMs());
    SB_ORIGINAL(sub_82251B20)(ctx, base);
    if (s_enabled && !steps)
        PPC_STORE_U32(icon + kCount, count);
    if (s_log)
        fprintf(stderr, "[mappolice] clock %.3f icon %08X: drawn with %d, keeps %d%s\n", clockMs, icon, int32_t(count),
            int32_t(PPC_LOAD_U32(icon + kCount)), PPC_LOAD_U8(icon + kHidden) ? " (hidden)" : "");
}

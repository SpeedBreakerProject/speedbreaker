// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See eye_adaptation.h.
//
// One function override (the generated functions are weak; no ppc/
// regeneration): sub_82223220, the exposure's step, once a picture on the
// thread that plays the frame (Smooth Motion's in-between picture runs it too
// and puts it back, game/hfr.cpp). It runs as always, with the measured
// brightness of Goal while it does.
// NFSMW_EYE_ADAPTATION=0 leaves the step to the game (an A/B switch: twice as
// fast at 60 fps as at 30). NFSMW_HFR_EXPOSURE_LOG=<from s>,<count>: each
// step: the exposure's brightness before and after, the measured one, and
// whether it was the in-between picture's.
#include <stdafx.h>
#include <region/region.h>
#include "eye_adaptation.h"
#include "frame_time.h"
#include "hfr.h"

#include <kernel/function.h>

#include <atomic>
#include <bit>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace
{
    using namespace game::eye_adaptation;

    const bool s_enabled = [] {
        const char* v = std::getenv("NFSMW_EYE_ADAPTATION");
        const bool on = !(v && v[0] == '0');
        if (!on)
            fprintf(stderr, "[eye] NFSMW_EYE_ADAPTATION=0: the exposure moves by the picture (twice the 360's pace at 60 fps)\n");
        return on;
    }();
    std::atomic<int> s_logLeft = [] {
        const char* v = std::getenv("NFSMW_HFR_EXPOSURE_LOG");
        const char* c = v ? std::strchr(v, ',') : nullptr;
        return v ? (c ? std::atoi(c + 1) : 120) : 0;
    }();
    const double s_logFrom = [] { const char* v = std::getenv("NFSMW_HFR_EXPOSURE_LOG"); return v ? std::atof(v) : 0.0; }();
    const auto s_start = std::chrono::steady_clock::now();

    float LoadF(uint8_t* base, uint32_t a) { return std::bit_cast<float>(uint32_t(PPC_LOAD_U32(a))); }
}

SB_HOOK(sub_82223220)
{
    hfrdiag::CountExposure();
    const bool log = s_logLeft.load(std::memory_order_relaxed) > 0 &&
        std::chrono::duration<double>(std::chrono::steady_clock::now() - s_start).count() >= s_logFrom;
    const float before = LoadF(base, kAdapted), measured = LoadF(base, kMeasured);
    const bool between = hfr::InBetween();
    const float goal = s_enabled && !PPC_LOAD_U8(kTakeOver) ? Goal(before, measured, game::CurrentFrameMs()) : measured;
    if (goal != measured)
        PPC_STORE_U32(kMeasured, std::bit_cast<uint32_t>(goal));
    SB_ORIGINAL(sub_82223220)(ctx, base);
    if (goal != measured)
        PPC_STORE_U32(kMeasured, std::bit_cast<uint32_t>(measured));
    if (log && s_logLeft.fetch_sub(1) > 0)
        fprintf(stderr, "[hfrexpo] %s adapted %.6f -> %.6f measured %.6f\n", between ? "between" : "real", before,
            LoadF(base, kAdapted), measured);
}

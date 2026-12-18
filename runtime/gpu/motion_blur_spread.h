// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once
#include <algorithm>

// Shared by the shader and its CPU tests. All distances are in picture pixels.
#define SB_BLUR_SPREAD_FUNCTION                                                                                 \
    bool sbBlurSpreadReaches(float dx, float dy, float vx, float vy, float shutter, float maxPixels)             \
    {                                                                                                           \
        float speed2 = vx * vx + vy * vy;                                                                       \
        float along = dx * vx + dy * vy;                                                                        \
        float across = dx * vy - dy * vx;                                                                       \
        float capped2 = min(speed2, maxPixels * maxPixels);                                                      \
        return speed2 > 0.000001f && across * across <= 2.25f * speed2 &&                                      \
            along * along <= capped2 * speed2 * shutter * shutter * 0.25f;                                     \
    }
#define SB_BLUR_STRINGIFY_(...) #__VA_ARGS__
#define SB_BLUR_STRINGIFY(...) SB_BLUR_STRINGIFY_(__VA_ARGS__)
#define GLSL_BLUR_SPREAD SB_BLUR_STRINGIFY(SB_BLUR_SPREAD_FUNCTION)

namespace gpu::motionblur
{
    using std::min;
    inline SB_BLUR_SPREAD_FUNCTION
}

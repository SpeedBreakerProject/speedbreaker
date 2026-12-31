// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Live picture-wide color controls (Settings > Display > Yellow Filter and
// Color Saturation; 0%..200%, 100% = original game look).
//
// - Runs once per presented game frame in video/presenter.cpp before scaling,
//   Brightness / Display Gamma / Cooler Colors, and HDR composition, so the 3D
//   scene, rearview mirror, HUD, menus, and movies all stay consistent while
//   leaving SpeedBreaker's settings overlay untouched.
// - Completely bypassed (zero GPU pass) when both settings are at 100%.
// - Slider changes pass straight through a 16-byte compute push constant,
//   applying live with zero shader or pipeline rebuilds.
//
// Vulkan-free: tests/shader_patch_test.cpp checks the clamped parameters and
// compute GLSL shader.
#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace video::post_grade
{
    struct LiveParams
    {
        float saturation = 1.00f;   // 0.0 .. 2.0 (1.0 = 100% original)
        float yellowFilter = 1.00f; // 0.0 .. 2.0 (1.0 = 100% original yellow cast)

        bool operator==(const LiveParams&) const = default;
    };

    inline LiveParams MakeLiveParams(int32_t saturationPct, int32_t yellowFilterPct)
    {
        return LiveParams{
            .saturation = std::clamp(float(saturationPct) / 100.0f, 0.0f, 2.0f),
            .yellowFilter = std::clamp(float(yellowFilterPct) / 100.0f, 0.0f, 2.0f),
        };
    }

    inline bool NeedsPass(const LiveParams& params)
    {
        return std::abs(params.saturation - 1.0f) > 1e-4f || std::abs(params.yellowFilter - 1.0f) > 1e-4f;
    }

    inline constexpr const char* kComputeGlsl = R"(#version 460
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D src;
layout(set = 0, binding = 1, rgba8) uniform writeonly image2D dst;
layout(push_constant) uniform P { ivec2 size; float saturation; float yellowFilter; } p;

void main()
{
    ivec2 pix = ivec2(gl_GlobalInvocationID.xy);
    if (pix.x >= p.size.x || pix.y >= p.size.y)
        return;
    vec4 texel = texelFetch(src, pix, 0);
    float sbSat = p.saturation;
    float sbYellow = p.yellowFilter;
    vec3 sbRgb = max(texel.rgb, vec3(0.0));
    if (abs(sbSat - 1.0) > 1e-4 || abs(sbYellow - 1.0) > 1e-4)
    {
        vec3 sbLin = pow(sbRgb, vec3(2.2));
        const vec3 sbLumaW = vec3(0.2126, 0.7152, 0.0722);

        if (sbYellow < 0.9999)
        {
            float sbDeYellow = clamp(1.0 - sbYellow, 0.0, 1.0);
            float sbLum0 = dot(sbLin, sbLumaW);
            vec3 sbWb = mix(vec3(1.0), vec3(0.94, 0.95, 1.38), sbDeYellow);
            vec3 sbNorm = sbLin * sbWb;
            float sbLum1 = dot(sbNorm, sbLumaW);
            sbNorm *= (sbLum0 / max(sbLum1, 1e-5));
            float sbChroma = clamp((sbNorm.r + sbNorm.g) * 0.5 - sbNorm.b, 0.0, 1.0);
            sbNorm.b += sbChroma * 0.14 * sbDeYellow * smoothstep(0.01, 0.25, sbLum0);
            sbNorm = max(sbNorm, vec3(0.0));
            float sbLum2 = dot(sbNorm, sbLumaW);
            sbLin = sbNorm * (sbLum0 / max(sbLum2, 1e-5));
        }
        else if (sbYellow > 1.0001)
        {
            float sbExtraYellow = clamp(sbYellow - 1.0, 0.0, 1.0);
            float sbLum0 = dot(sbLin, sbLumaW);
            vec3 sbWbWarm = mix(vec3(1.0), vec3(1.16, 1.05, 0.56), sbExtraYellow);
            vec3 sbWarm = sbLin * sbWbWarm;
            float sbLum1 = dot(sbWarm, sbLumaW);
            sbLin = sbWarm * (sbLum0 / max(sbLum1, 1e-5));
        }

        if (abs(sbSat - 1.0) > 1e-4)
        {
            float sbLum = dot(sbLin, sbLumaW);
            float sbMaxC = max(sbLin.r, max(sbLin.g, sbLin.b));
            float sbMinC = min(sbLin.r, min(sbLin.g, sbLin.b));
            float sbSpread = sbMaxC - sbMinC;
            float sbVibBoost = (sbSat > 1.0) ? (1.0 + (sbSat - 1.0) * 0.35 * (1.0 - clamp(sbSpread * 1.4, 0.0, 1.0))) : sbSat;
            float sbEffSat = (sbSat > 1.0) ? mix(sbSat, sbVibBoost, 0.45) : sbSat;
            sbLin = max(mix(vec3(sbLum), sbLin, sbEffSat), vec3(0.0));
        }

        float sbLumPeak = clamp(dot(sbLin, sbLumaW), 0.0, 1.0);
        float sbPeak = max(sbLin.r, max(sbLin.g, sbLin.b));
        if (sbPeak > 1.0)
            sbLin = vec3(sbLumPeak) + (sbLin - vec3(sbLumPeak)) * ((1.0 - sbLumPeak) / max(sbPeak - sbLumPeak, 1e-5));

        sbRgb = pow(clamp(sbLin, vec3(0.0), vec3(1.0)), vec3(1.0 / 2.2));
    }
    imageStore(dst, pix, vec4(sbRgb, texel.a));
}
)";
}

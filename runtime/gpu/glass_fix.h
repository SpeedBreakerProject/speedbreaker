// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// World glass transparency fix (Settings > Fixes > Fix Bus Depot Glass, GitHub
// #22): fixes opaque / over-bright architectural world glass (such as the Bus
// Depot canopy and glass walls) to clean blue-black translucent panes with
// visible mullions and zero reflection, while leaving vehicle windows, clear
// phone booths, opaque storefront buildings, and the HUD rearview mirror
// untouched.
//
// Vulkan-free: tests/shader_patch_test.cpp checks the shader fingerprints,
// blend resolution, and GLSL splices.
#pragma once

#include "shader_translator.h"

#include <array>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace gpu::glass_fix
{
    // Vehicle-only vertex-shader 32-bit upper hash prefixes (excluding shared
    // world/prop shaders: 0x580d1cb7/0x4ad5b44a/0xabfb2daf used for props &
    // smackables, and 0x50eb5376/0x9fd9f10d used for worldreflect glass/buildings).
    inline constexpr std::array<uint32_t, 4> kVehicleVertexPrefixes = {
        0xf3cb08fa, 0x31a7fc62, 0x42832b91, 0xb32bfe28,
    };

    inline bool IsVehicleVertexPrefix(uint32_t hiHash)
    {
        for (uint32_t p : kVehicleVertexPrefixes)
            if (p == hiHash)
                return true;
        return false;
    }

    constexpr uint32_t kGlassBlendSrcAlpha = 0x07060706u;

    constexpr uint32_t PopCount64(uint64_t v)
    {
        uint32_t c = 0;
        while (v != 0ull)
        {
            v &= v - 1ull;
            ++c;
        }
        return c;
    }

    inline constexpr uint64_t kGlassReflectPs = 0xA0910BAF65176645ull;

    // Dedicated architectural glass shader (fx\compiled\glassreflectshader.fx.o -> ps_a0910baf65176645):
    // 2D slots 0+1+2 (diffuse + unfolded 2D reflection + shadow = 7u), no cubemap, RT0 only,
    // no constRelative, c[0..2] + c[252..255].
    inline bool IsDedicatedGlassShaderInfo(uint32_t texture2DMask, uint32_t textureCubeMask, uint32_t colorTargetMask,
        bool constRelative, const uint64_t (&constUsed)[4])
    {
        return texture2DMask == 7u && textureCubeMask == 0u && colorTargetMask == 1u && !constRelative &&
            constUsed[0] == 7ull && constUsed[1] == 0ull && constUsed[2] == 0ull &&
            constUsed[3] == 0xF000000000000000ull;
    }

    inline bool IsDedicatedGlassShader(const TranslatedShader& info)
    {
        return !info.usesKill && IsDedicatedGlassShaderInfo(info.texture2DMask, info.textureCubeMask,
            info.colorTargetMask, info.constRelative, info.constUsed);
    }

    // NFSMW's world reflection / glass pixel-shader fingerprints:
    // - Dedicated architectural glass (ps_a0910baf65176645): 2D slots 0+1+2 (7u),
    //   cubemap 0, RT0 only, c[0..2] + c[252..255], !usesKill.
    // - Unshadowed worldreflect (ps_ca76762889702178): 2D slot 0 (1u), cubemap
    //   slot 1 (2u), RT0 only, <= 2 total constants.
    // - Shadowed worldreflect (ps_781d5cda69b100b2): 2D slots 0+2 (5u), cubemap
    //   slot 1 (2u), RT0 only, c[0..3] + <= 8 total constants.
    // Note: ps_40d7f669a326708d (2d=1, cube=2, c[0..7]) draws the 2D HUD rearview mirror
    // and car shader, so it must stay excluded (totalConsts <= 2u for 2d=1, cube=2).
    inline bool IsGlassReflectInfo(uint32_t texture2DMask, uint32_t textureCubeMask, uint32_t colorTargetMask,
        bool constRelative, const uint64_t (&constUsed)[4])
    {
        if (IsDedicatedGlassShaderInfo(texture2DMask, textureCubeMask, colorTargetMask, constRelative, constUsed))
            return true;
        if (textureCubeMask != 2u || colorTargetMask != 1u || constRelative)
            return false;
        const uint32_t totalConsts = PopCount64(constUsed[0]) + PopCount64(constUsed[1]) +
            PopCount64(constUsed[2]) + PopCount64(constUsed[3]);
        if (texture2DMask == 1u)
            return totalConsts <= 2u;
        if (texture2DMask == 5u)
            return constUsed[0] == 0xFu && totalConsts <= 8u;
        return false;
    }

    inline bool IsGlassReflectShader(const TranslatedShader& info)
    {
        return IsGlassReflectInfo(info.texture2DMask, info.textureCubeMask, info.colorTargetMask,
            info.constRelative, info.constUsed) &&
            (info.textureCubeMask != 0u || !info.usesKill);
    }

    // Resolves pipeline RB_BLENDCONTROL0 and u.drawInfo[3].w for a world glass draw:
    //   0 = untouched (fix off, not worldreflect, vehicle draw, or opaque z-write draw)
    //   1 = blended world glass with ONE source blend (premultiplied/additive-env)
    //   2 = blended world glass with alpha source blend (e.g. SRC_ALPHA, INV_SRC_ALPHA)
    //   3 = world glass whose blend was forced to SRC_ALPHA/INV_SRC_ALPHA (was OFF or additive)
    inline uint32_t ResolveWorldGlassBlend(bool fixBusDepotGlass, bool isGlassShader, bool isVehicleDraw,
        bool zWriteEnable, uint32_t origBlend0, uint32_t& outBlend0, bool dedicatedGlass = false)
    {
        outBlend0 = origBlend0;
        if (!fixBusDepotGlass || !isGlassShader || isVehicleDraw || (zWriteEnable && origBlend0 == ~0u))
            return 0u;
        if (dedicatedGlass)
        {
            // Keep opaque/depth-writing buildings (e.g. storefront walls with window specs) untouched;
            // only patch genuinely blended non-depth-writing architectural glass (Bus Depot glass).
            if (zWriteEnable || origBlend0 == ~0u)
                return 0u;
            outBlend0 = kGlassBlendSrcAlpha;
            return 3u;
        }
        const uint32_t dstFactor = origBlend0 == ~0u ? 0u : ((origBlend0 >> 8) & 0x1Fu);
        if (origBlend0 == ~0u || dstFactor == 0u || dstFactor == 1u)
        {
            outBlend0 = kGlassBlendSrcAlpha;
            return 3u;
        }
        const uint32_t srcFactor = origBlend0 & 0x1Fu;
        return srcFactor == 1u ? 1u : 2u;
    }

    inline uint32_t GlassFixMode(bool fixBusDepotGlass, bool isGlassShader, bool isVehicleDraw, uint32_t blendControl0)
    {
        uint32_t unusedBlend = blendControl0;
        return ResolveWorldGlassBlend(fixBusDepotGlass, isGlassShader, isVehicleDraw, true, blendControl0, unusedBlend);
    }

    inline void WriteDrawInfo(uint8_t* drawInfo3Bytes, uint32_t glassFixMode)
    {
        const uint32_t words[4] = { 0u, 0u, 0u, glassFixMode };
        std::memcpy(drawInfo3Bytes, words, sizeof(words));
    }

    inline constexpr std::string_view kOut0Anchor = "#ifdef OUT0\n    o_c0 = o_color[0];";

    inline constexpr std::string_view kGlassPatchGlsl =
        "#ifdef OUT0\n"
        "    // sbGlassFix: Issue #22 0% reflection, clean translucent medium blue-black tint on world glass\n"
        "    {\n"
        "        uint sbGlassFix = u.drawInfo[3].w;\n"
        "        if (sbGlassFix != 0u)\n"
        "        {\n"
        "            float sbAlpha = clamp(o_color[0].a, 0.0, 1.0);\n"
        "            float sbVisible = (sbGlassFix == 3u) ? 1.0 : smoothstep(0.02, 0.08, sbAlpha);\n"
        "            if (sbVisible > 1e-4)\n"
        "            {\n"
        "                float sbTargetAlpha = 0.42;\n"
        "                vec3 sbTint = vec3(0.04, 0.09, 0.17);\n"
        "                o_color[0].a = mix(sbAlpha, sbTargetAlpha, sbVisible);\n"
        "                vec3 sbOut = (sbGlassFix == 1u) ? (sbTint * o_color[0].a) : sbTint;\n"
        "                o_color[0].rgb = mix(max(o_color[0].rgb, vec3(0.0)), sbOut, sbVisible);\n"
        "            }\n"
        "        }\n"
        "    }\n"
        "    o_c0 = o_color[0];";

    inline constexpr std::string_view kDedicatedGlassPatchGlsl =
        "#ifdef OUT0\n"
        "    // sbGlassFix: Issue #22 0% reflection, blue-black tinted panes with visible mullion borders\n"
        "    {\n"
        "        uint sbGlassFix = u.drawInfo[3].w;\n"
        "        if (sbGlassFix != 0u)\n"
        "        {\n"
        "            float sbTexLuma = dot(sbGlassDiffuse.rgb, vec3(0.25, 0.50, 0.25));\n"
        "            float sbPaneMask = smoothstep(0.22, 0.31, sbTexLuma);\n"
        "            float sbPaneTone = mix(0.88, 1.08, clamp((sbTexLuma - 0.31) * 4.5, 0.0, 1.0));\n"
        "            vec3 sbPaneColor = vec3(0.04, 0.09, 0.17) * sbPaneTone;\n"
        "            vec3 sbBorderColor = vec3(0.016, 0.024, 0.036);\n"
        "            o_color[0].rgb = mix(sbBorderColor, sbPaneColor, sbPaneMask);\n"
        "            o_color[0].a = mix(0.72, 0.40, sbPaneMask);\n"
        "        }\n"
        "    }\n"
        "    o_c0 = o_color[0];";

    inline constexpr std::string_view kGlassTex1Sample =
        "vec4 tdata = texture(t2d_1, vec2(r[3].z, r[3].w), fetchLodBias(1u));";

    inline constexpr std::string_view kGlassTex1Patched =
        "vec4 sbTex1 = texture(t2d_1, vec2(r[3].z, r[3].w), fetchLodBias(1u)); "
        "vec4 tdata = (u.drawInfo[3].w != 0u) ? vec4(0.0) : sbTex1;";

    inline void InjectDedicatedGlassDiffuse(std::string& glsl)
    {
        for (std::string_view anchor : { std::string_view("\nvoid main()\n{\n"), std::string_view("void main() {\n") })
        {
            const size_t mainPos = glsl.find(anchor);
            if (mainPos != std::string::npos)
            {
                glsl.insert(mainPos + anchor.size(), "    vec4 sbGlassDiffuse = vec4(0.45);\n");
                break;
            }
        }
        size_t pos = 0;
        while ((pos = glsl.find("vec4 tdata = ", pos)) != std::string::npos)
        {
            const size_t lineEnd = glsl.find('\n', pos);
            if (lineEnd == std::string::npos)
                break;
            const std::string_view line(glsl.data() + pos, lineEnd - pos);
            if (line.find("(t2d_0,") != std::string::npos)
            {
                glsl.insert(lineEnd + 1, "            sbGlassDiffuse = tdata;\n");
                break;
            }
            pos = lineEnd + 1;
        }
    }

    inline bool SpliceBeforeOut0(std::string& glsl, std::string_view marker, std::string_view replacement)
    {
        if (glsl.find(marker) != std::string::npos)
            return false;
        const size_t pos = glsl.rfind(kOut0Anchor);
        if (pos == std::string::npos)
            return false;
        glsl.replace(pos, kOut0Anchor.size(), replacement);
        return true;
    }

    inline bool PatchPixelShaderGlsl(const TranslatedShader& info, std::string& glsl)
    {
        if (!IsGlassReflectShader(info))
            return false;
        if (IsDedicatedGlassShader(info))
        {
            if (glsl.find("sbGlassFix") != std::string::npos)
                return false;
            InjectDedicatedGlassDiffuse(glsl);
            const size_t tex1Pos = glsl.find(kGlassTex1Sample);
            if (tex1Pos != std::string::npos)
                glsl.replace(tex1Pos, kGlassTex1Sample.size(), kGlassTex1Patched);
            return SpliceBeforeOut0(glsl, "sbGlassFix", kDedicatedGlassPatchGlsl);
        }
        return SpliceBeforeOut0(glsl, "sbGlassFix", kGlassPatchGlsl);
    }
}

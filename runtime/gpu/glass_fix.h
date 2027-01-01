// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// World glass transparency fix (Settings > Fixes > Fix Bus Depot Glass, GitHub
// #22): the over-bright glass of Rosewood's bus depot, and of the footbridges
// over the highway in Downtown Rockport, becomes clean blue-black translucent
// panes with visible mullions and zero reflection. Both are drawn with one
// shader of their own (fx\compiled\glassreflectshader.fx.o). The game's two
// general reflection shaders (ps_ca76762889702178, ps_781d5cda69b100b2) are left
// alone: with them the game draws the police cars' windows, lettering, stripes
// and antennas.
//
// Vulkan-free: tests/shader_patch_test.cpp checks the shader fingerprints,
// blend resolution, and GLSL splices.
#pragma once

#include "shader_translator.h"

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace gpu::glass_fix
{
    constexpr uint32_t kGlassBlendSrcAlpha = 0x07060706u;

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

    // Resolves pipeline RB_BLENDCONTROL0 and u.drawInfo[3].w for a draw of the glass shader:
    //   0 = untouched (fix off, another shader, or a draw that is opaque or writes depth: shop fronts and other buildings)
    //   1 = blended glass, its blend set to SRC_ALPHA/INV_SRC_ALPHA
    inline uint32_t ResolveWorldGlassBlend(bool fixBusDepotGlass, bool isGlassShader, bool zWriteEnable, uint32_t origBlend0,
        uint32_t& outBlend0)
    {
        outBlend0 = origBlend0;
        if (!fixBusDepotGlass || !isGlassShader || zWriteEnable || origBlend0 == ~0u)
            return 0u;
        outBlend0 = kGlassBlendSrcAlpha;
        return 1u;
    }

    inline void WriteDrawInfo(uint8_t* drawInfo3Bytes, uint32_t glassFixMode)
    {
        const uint32_t words[4] = { 0u, 0u, 0u, glassFixMode };
        std::memcpy(drawInfo3Bytes, words, sizeof(words));
    }

    inline constexpr std::string_view kOut0Anchor = "#ifdef OUT0\n    o_c0 = o_color[0];";

    inline constexpr std::string_view kDedicatedGlassPatchGlsl =
        "#ifdef OUT0\n"
        "    // sbGlassFix: Issue #22 0% reflection, blue-black tinted panes with visible mullion borders\n"
        "    {\n"
        "        uint sbGlassFix = u.drawInfo[3].w;\n"
        "        if (sbGlassFix != 0u)\n"
        "        {\n"
        "            float sbTexLuma = dot(sbGlassDiffuse.rgb, vec3(0.25, 0.50, 0.25));\n"
        "            float sbPaneMask = smoothstep(0.30, 0.41, sbTexLuma);\n"
        "            float sbPaneTone = mix(0.86, 1.08, clamp((sbTexLuma - 0.38) * 5.0, 0.0, 1.0));\n"
        "            vec3 sbPaneColor = vec3(0.04, 0.09, 0.17) * sbPaneTone;\n"
        "            vec3 sbBorderColor = vec3(0.008, 0.014, 0.024);\n"
        "            o_color[0].rgb = mix(sbBorderColor, sbPaneColor, sbPaneMask);\n"
        "            o_color[0].a = mix(0.85, 0.40, sbPaneMask);\n"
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
        if (!IsDedicatedGlassShader(info) || glsl.find("sbGlassFix") != std::string::npos)
            return false;
        InjectDedicatedGlassDiffuse(glsl);
        const size_t tex1Pos = glsl.find(kGlassTex1Sample);
        if (tex1Pos != std::string::npos)
            glsl.replace(tex1Pos, kGlassTex1Sample.size(), kGlassTex1Patched);
        return SpliceBeforeOut0(glsl, "sbGlassFix", kDedicatedGlassPatchGlsl);
    }
}

// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once
#include "shader_translator.h"
#include <string>

namespace skeletal_shader
{
    constexpr uint64_t kCharacterShader = 0x4019f9b0b22efdbdull;
    // The renderer appends per-draw data after the guest constants (XenosConstants, 4 drawInfo
    // vec4s) in the ring buffer: the vehicle velocity block first, then the skeletal previous
    // constants, both read through g_ring at pc.constRing + offset.
    constexpr uint32_t kConstantsEnd = (512 + 48 + 2 + 8 + 4) * 16;
    constexpr uint32_t kVehicleInfoOffset = kConstantsEnd;
    constexpr uint32_t kVehicleInfoBytes = 6 * 16;
    constexpr uint32_t kPreviousOffset = kVehicleInfoOffset + kVehicleInfoBytes;

    inline std::string Vertex(const std::string& source, uint32_t registers)
    {
        std::string glsl = source;
        const size_t function = glsl.find("void runVertex(uint logicalIndex)");
        if (function == std::string::npos)
            return {};
        glsl.insert(function, "layout(location = 15) out vec4 sbPreviousClip;\n"
            "vec4 sbPreviousConstant(uint i)\n{\n"
            "    uint w = (pc.constRing + " + std::to_string(kPreviousOffset) + "u) / 4u + i * 4u;\n"
            "    return uintBitsToFloat(uvec4(g_ring[w], g_ring[w + 1u], g_ring[w + 2u], g_ring[w + 3u]));\n"
            "}\n");
        constexpr std::string_view find = "vec4 vres = floor(r[0].wyzz);";
        constexpr std::string_view replacement = R"GLSL(
        vec3 sbIndices = floor(r[0].yzw) * sbPreviousConstant(73u).xxx;
        // Clamped into the bones of the previous constants and compared with the raw value: a finite
        // index in range passes, one out of range or not a number does not, and the clamped copy
        // keeps the lookup below in range whatever fast math makes of the comparison (Metal
        // compiles shaders with fast math and may optimise isnan/isinf away).
        vec3 sbBones = clamp(sbIndices, vec3(0.0), vec3(60.0));
        sbPreviousClip = vec4(0.0);
        if (all(equal(sbIndices, sbBones)))
        {
            vec4 sbSkin = vec4(0.0);
            for (int sbBone = 0; sbBone < 3; ++sbBone)
            {
                uint sbBase = 9u + uint(sbBones[sbBone]);
                vec4 sbP = vec4(dp4(sbPreviousConstant(sbBase), r[8]),
                    dp4(sbPreviousConstant(sbBase + 1u), r[8]),
                    dp4(sbPreviousConstant(sbBase + 2u), r[8]),
                    dp4(sbPreviousConstant(sbBase + 3u), r[8]));
                sbSkin += xmul(sbP, vec4(r[3][sbBone]));
            }
            sbPreviousClip = vec4(dp4(sbSkin, sbPreviousConstant(0u)), dp4(sbSkin, sbPreviousConstant(1u)),
                dp4(sbSkin, sbPreviousConstant(2u)), dp4(sbSkin, sbPreviousConstant(3u)));
            sbPreviousClip.xy += sbPreviousClip.w * sbPreviousConstant(4u).xy;
        }
        vec4 vres = floor(r[0].wyzz);)GLSL";
        if (!gpu::ReplaceShaderStatement(glsl, find, replacement, registers))
            return {};
        constexpr std::string_view output = "    gl_Position = pos;";
        const size_t pos = glsl.find(output);
        if (pos == std::string::npos)
            return {};
        glsl.insert(pos, R"GLSL(    if ((pc.flags & 2u) == 0u) sbPreviousClip.w = sbPreviousClip.w != 0.0 ? clamp(1.0 / sbPreviousClip.w, 1e-6, 1e30) : 0.0;
    if ((pc.flags & 4u) != 0u) sbPreviousClip.xy *= sbPreviousClip.w;
)GLSL");
        return glsl;
    }

    inline std::string Pixel(const std::string& source, uint32_t registers)
    {
        std::string glsl = source;
        const size_t main = glsl.rfind("void main()");
        if (main == std::string::npos)
            return {};
        glsl.insert(main, "layout(location = 15) in vec4 sbPreviousClip;\n"
            "vec4 sbVehicleInfo(uint i)\n{\n"
            "    uint w = (pc.constRing + " + std::to_string(kVehicleInfoOffset) + "u) / 4u + i * 4u;\n"
            "    return uintBitsToFloat(uvec4(g_ring[w], g_ring[w + 1u], g_ring[w + 2u], g_ring[w + 3u]));\n"
            "}\n");
        if (!gpu::ReplaceShaderStatement(glsl, "o_c3 = o_color[3];", R"GLSL({
        vec4 sbMap = sbVehicleInfo(4u);
        vec2 sbNdc = gl_FragCoord.xy * sbMap.xy + sbMap.zw;
        // A w of 0 or less is a vertex without a valid previous clip (the vertex shader leaves
        // sbPreviousClip zero); !(w > 1e-6) also rejects a not-a-number w and its reciprocal is
        // clamped finite. The velocity is clamped rather than tested with isnan/isinf: Metal
        // compiles its shaders with fast math, which may optimise those tests away.
        if (!(sbPreviousClip.w > 1e-6))
            o_c3 = vec4(1000.0, 0.0, 0.0, 0.0);
        else {
            float sbYScale = sbVehicleInfo(5u).y;
            vec2 sbVelocity = (sbPreviousClip.xy / sbPreviousClip.w - sbNdc) * vec2(0.5, sbYScale);
            o_c3 = vec4(clamp(sbVelocity, vec2(-16.0), vec2(16.0)), 0.0, 0.0);
        }
    })GLSL", registers))
            return {};
        return glsl;
    }
}

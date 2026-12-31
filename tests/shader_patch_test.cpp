// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/shader_translator.h>
#include <gpu/motion_blur_spread.h>
#include <gpu/glass_fix.h>
#include <gpu/skeletal_shader.h>
#include <cassert>

int main()
{
    using gpu::motionblur::sbBlurSpreadReaches;
    assert(sbBlurSpreadReaches(3.0f, 0.0f, 20.0f, 0.0f, 0.4f, 40.0f));
    assert(sbBlurSpreadReaches(-3.0f, 0.0f, 20.0f, 0.0f, 0.4f, 40.0f));
    assert(!sbBlurSpreadReaches(0.0f, 3.0f, 20.0f, 0.0f, 0.4f, 40.0f));
    assert(!sbBlurSpreadReaches(3.0f, 0.0f, 10.0f, 0.0f, 0.4f, 40.0f));
    assert(sbBlurSpreadReaches(3.0f, 0.0f, 10.0f, 0.0f, 0.8f, 40.0f));
    assert(sbBlurSpreadReaches(2.0f, 2.0f, 20.0f, 20.0f, 0.4f, 40.0f));
    assert(!sbBlurSpreadReaches(2.0f, -2.0f, 20.0f, 20.0f, 0.4f, 40.0f));
    assert(!sbBlurSpreadReaches(3.0f, 0.0f, 0.0f, 0.0f, 0.4f, 40.0f));
    assert(!sbBlurSpreadReaches(9.0f, 0.0f, 100.0f, 0.0f, 0.4f, 40.0f));

    constexpr std::string_view find = "vec4 vres = (xmul(r[5].xyzz, r[0].xxxx) + r[3].xyzz);";
    constexpr std::string_view replacement = "vec4 vres = r[3]; vec4 previous = r[0];";
    for (const bool scalar : { false, true })
    {
        const std::string prefix = scalar ? "vec4 r0, r3, r5;\n" : "vec4 r[R_COUNT];\n";
        const std::string statement = scalar ? "vec4 vres = (xmul(r5.xyzz, r0.xxxx) + r3.xyzz);" : std::string(find);
        const std::string nativeVariant = "\nfloat shadow = spcfW(depths); vec4 ui = sharpTex2D(uv);";
        std::string glsl = prefix + statement + nativeVariant;
        assert(gpu::ReplaceShaderStatement(glsl, find, replacement, 16));
        assert(glsl == prefix + (scalar ? "vec4 vres = r3; vec4 previous = r0;" : std::string(replacement)) + nativeVariant);
        const std::string patched = glsl;
        assert(!gpu::ReplaceShaderStatement(glsl, find, replacement, 16));
        assert(glsl == patched);
    }

    std::string glsl = "vec4 r0; o_c3 = o_color[3];";
    assert(gpu::ReplaceShaderStatement(glsl, "o_c3 = o_color[3];", "o_c3 = r[0] + other_r[3];", 16));
    assert(glsl == "vec4 r0; o_c3 = r0 + other_r[3];");
    const std::string original = glsl;
    assert(!gpu::ReplaceShaderStatement(glsl, "o_c3 = r[0] + other_r[3];", "o_c3 = r[index];", 16));
    assert(glsl == original);

    for (const bool scalar : { false, true })
    {
        const std::string source = (scalar ? "vec4 r0, r3, r8;\n" : "vec4 r[R_COUNT];\n") +
            std::string("void runVertex(uint logicalIndex) { ") +
            (scalar ? "vec4 vres = floor(r0.wyzz);" : "vec4 vres = floor(r[0].wyzz);") +
            " }\nvoid main() {     gl_Position = pos; }\n";
        const std::string patched = skeletal_shader::Vertex(source, 9);
        assert(!patched.empty() && patched.find("sbPreviousClip") != std::string::npos);
        assert(patched.find(scalar ? "r0.yzw" : "r[0].yzw") != std::string::npos);
        // Bone indices are clamped and compared instead of tested with isnan/isinf (Metal's fast math
        // may drop those tests); the lookup uses the clamped copy and the reciprocal never divides by 0.
        assert(patched.find("any(isnan") == std::string::npos && patched.find("any(isinf") == std::string::npos);
        assert(patched.find("vec3 sbBones = clamp(sbIndices, vec3(0.0), vec3(60.0));") != std::string::npos);
        assert(patched.find("if (all(equal(sbIndices, sbBones)))") != std::string::npos);
        assert(patched.find("uint sbBase = 9u + uint(sbBones[sbBone]);") != std::string::npos);
        assert(patched.find("sbPreviousClip.w = sbPreviousClip.w != 0.0 ? clamp(1.0 / sbPreviousClip.w, 1e-6, 1e30) : 0.0;") != std::string::npos);
        assert(skeletal_shader::Vertex("void main() {}", 9).empty());
    }
    // The shared XenosConstants block stays the 4 drawInfo vec4s the game's shaders have; the
    // velocity variants read their per-draw data from the ring instead.
    assert(std::string_view(gpu::ShaderCommonGlsl()).find("uvec4 drawInfo[4];") != std::string_view::npos);
    assert(std::string_view(gpu::ShaderCommonGlsl()).find("uvec4 drawInfo[8];") == std::string_view::npos);
    const std::string pixel = "vec4 r[R_COUNT];\nvoid main() { o_c3 = o_color[3]; }\n";
    const std::string skeletalPixel = skeletal_shader::Pixel(pixel, 16);
    assert(skeletalPixel.find("sbPreviousClip") != std::string::npos);
    assert(skeletalPixel.find("sbVehicleInfo") != std::string::npos);
    assert(skeletalPixel.find("g_ring") != std::string::npos);
    assert(skeletalPixel.find("drawInfo") == std::string::npos);
    // The invalid previous clip is rejected by a comparison that is false for a not-a-number w, and
    // the velocity is clamped to a bounded vector instead of tested with isnan/isinf.
    assert(skeletalPixel.find("any(isnan") == std::string::npos && skeletalPixel.find("any(isinf") == std::string::npos);
    assert(skeletalPixel.find("if (!(sbPreviousClip.w > 1e-6))") != std::string::npos);
    assert(skeletalPixel.find("o_c3 = vec4(clamp(sbVelocity, vec2(-16.0), vec2(16.0)), 0.0, 0.0);") != std::string::npos);
    assert(skeletal_shader::Pixel("void main() {}", 16).empty());

    // Issue #22 world architectural glass shader patch (gpu/glass_fix.h).
    {
        using namespace gpu::glass_fix;

        gpu::TranslatedShader glassInfo{};
        glassInfo.texture2DMask = 1u;
        glassInfo.textureCubeMask = 2u;
        glassInfo.colorTargetMask = 1u;
        glassInfo.constUsed[0] = 1ull;
        assert(IsGlassReflectShader(glassInfo));

        // Unshadowed worldreflect (ps_ca76762889702178: c[255] in constUsed[3])
        gpu::TranslatedShader glassHighConst{};
        glassHighConst.texture2DMask = 1u;
        glassHighConst.textureCubeMask = 2u;
        glassHighConst.colorTargetMask = 1u;
        glassHighConst.constUsed[3] = 1ull << 63;
        assert(IsGlassReflectShader(glassHighConst));

        // Shadowed worldreflect (ps_781d5cda69b100b2: 2d=5, cube=2, c0=0xF + c[254..255])
        gpu::TranslatedShader glassShadowed{};
        glassShadowed.texture2DMask = 5u;
        glassShadowed.textureCubeMask = 2u;
        glassShadowed.colorTargetMask = 1u;
        glassShadowed.constUsed[0] = 0xFull;
        glassShadowed.constUsed[3] = 0xC000000000000000ull;
        assert(IsGlassReflectShader(glassShadowed));

        // HUD rearview mirror / car shader (ps_40d7f669a326708d: 2d=1, cube=2, c[0..7]+c[255]) must NOT match
        gpu::TranslatedShader glassFresnel{};
        glassFresnel.texture2DMask = 1u;
        glassFresnel.textureCubeMask = 2u;
        glassFresnel.colorTargetMask = 1u;
        glassFresnel.constUsed[0] = 0xFFull;
        glassFresnel.constUsed[3] = 1ull << 63;
        assert(!IsGlassReflectShader(glassFresnel));

        // Dedicated glassreflectshader.fx.o (ps_a0910baf65176645: 2d=7, cube=0, rt=1, c0=7, c3=0xf000..., !usesKill)
        gpu::TranslatedShader dedicatedGlassInfo{};
        dedicatedGlassInfo.texture2DMask = 7u;
        dedicatedGlassInfo.textureCubeMask = 0u;
        dedicatedGlassInfo.colorTargetMask = 1u;
        dedicatedGlassInfo.constUsed[0] = 7ull;
        dedicatedGlassInfo.constUsed[3] = 0xF000000000000000ull;
        assert(IsDedicatedGlassShader(dedicatedGlassInfo));
        assert(IsGlassReflectShader(dedicatedGlassInfo));

        gpu::TranslatedShader nonDedicatedGlass = dedicatedGlassInfo;
        nonDedicatedGlass.usesKill = true;
        assert(!IsDedicatedGlassShader(nonDedicatedGlass));
        assert(!IsGlassReflectShader(nonDedicatedGlass));
        nonDedicatedGlass = dedicatedGlassInfo;
        nonDedicatedGlass.constUsed[0] = 0x3FFFFFFFull;  // worldreflect 2d=7
        assert(!IsDedicatedGlassShader(nonDedicatedGlass));
        assert(!IsGlassReflectShader(nonDedicatedGlass));
        nonDedicatedGlass = dedicatedGlassInfo;
        nonDedicatedGlass.constUsed[0] = 0xFull;  // waterseashader 2d=7
        nonDedicatedGlass.constUsed[3] = 0xE000000000000000ull;
        assert(!IsDedicatedGlassShader(nonDedicatedGlass));
        assert(!IsGlassReflectShader(nonDedicatedGlass));

        gpu::TranslatedShader nonGlass{};
        nonGlass = glassInfo;
        nonGlass.textureCubeMask = 0u;
        assert(!IsGlassReflectShader(nonGlass));
        nonGlass = glassInfo;
        nonGlass.texture2DMask = 3u;
        assert(!IsGlassReflectShader(nonGlass));
        nonGlass = glassInfo;
        nonGlass.colorTargetMask = 0u;
        assert(!IsGlassReflectShader(nonGlass));
        nonGlass = glassInfo;
        nonGlass.constUsed[0] = 0x7ull;  // 3-constant shader must not match
        assert(!IsGlassReflectShader(nonGlass));
        nonGlass = glassShadowed;
        nonGlass.constUsed[0] = 0x1FFull;
        assert(!IsGlassReflectShader(nonGlass));
        nonGlass = glassInfo;
        nonGlass.usesKill = true;  // alpha-tested variant still matches
        assert(IsGlassReflectShader(nonGlass));
        nonGlass.textureCubeMask = 0u;

        assert(IsVehicleVertexPrefix(0xf3cb08fau));
        assert(IsVehicleVertexPrefix(0xb32bfe28u));
        assert(!IsVehicleVertexPrefix(0x50eb5376u));
        assert(!IsVehicleVertexPrefix(0x9fd9f10du));
        assert(!IsVehicleVertexPrefix(0x580d1cb7u));
        assert(!IsVehicleVertexPrefix(0x12345678u));

        assert(GlassFixMode(false, true, false, 0x00010001u) == 0u);
        assert(GlassFixMode(true, true, false, ~0u) == 0u);
        assert(GlassFixMode(true, true, true, 0x00010001u) == 0u);
        assert(GlassFixMode(true, false, false, 0x00010001u) == 0u);
        assert(GlassFixMode(true, true, false, 0x07010701u) == 1u);
        assert(GlassFixMode(true, true, false, 0x07060706u) == 2u);
        assert(GlassFixMode(true, true, false, 0x070E070Eu) == 2u);
        assert(GlassFixMode(true, true, false, 0x01010101u) == 3u);

        uint32_t effBlend = ~0u;
        // Opaque world draw (zWrite=1, blend=OFF) must stay untouched
        assert(ResolveWorldGlassBlend(true, true, false, true, ~0u, effBlend) == 0u);
        assert(effBlend == ~0u);
        // Non-depth-writing unblended glass (zWrite=0, blend=OFF) switches to SRC_ALPHA/INV_SRC_ALPHA
        assert(ResolveWorldGlassBlend(true, true, false, false, ~0u, effBlend) == 3u);
        assert(effBlend == kGlassBlendSrcAlpha);
        // Additive glass (dst=ONE) switches to SRC_ALPHA/INV_SRC_ALPHA so outdoor sky can be darkened
        assert(ResolveWorldGlassBlend(true, true, false, false, 0x00010001u, effBlend) == 3u);
        assert(effBlend == kGlassBlendSrcAlpha);
        // Standard blended glass preserves native blend
        assert(ResolveWorldGlassBlend(true, true, false, false, 0x07060706u, effBlend) == 2u);
        assert(effBlend == 0x07060706u);
        // Dedicated glassreflectshader keeps opaque/depth-writing/vehicle buildings untouched,
        // and forces mode=3 + SRC_ALPHA/INV_SRC_ALPHA only on blended non-depth-writing glass.
        effBlend = ~0u;
        assert(ResolveWorldGlassBlend(false, true, false, false, 0x07060706u, effBlend, true) == 0u);
        assert(effBlend == 0x07060706u);
        assert(ResolveWorldGlassBlend(true, true, false, true, ~0u, effBlend, true) == 0u);
        assert(effBlend == ~0u);
        effBlend = ~0u;
        assert(ResolveWorldGlassBlend(true, true, false, true, 0x07060706u, effBlend, true) == 0u);
        assert(effBlend == 0x07060706u);
        effBlend = ~0u;
        assert(ResolveWorldGlassBlend(true, true, true, false, 0x07060706u, effBlend, true) == 0u);
        assert(effBlend == 0x07060706u);
        effBlend = ~0u;
        assert(ResolveWorldGlassBlend(true, true, false, false, ~0u, effBlend, true) == 0u);
        assert(effBlend == ~0u);
        effBlend = 0x07060706u;
        assert(ResolveWorldGlassBlend(true, true, false, false, 0x07060706u, effBlend, true) == 3u);
        assert(effBlend == kGlassBlendSrcAlpha);
        effBlend = 0x00010001u;
        assert(ResolveWorldGlassBlend(true, true, false, false, 0x00010001u, effBlend, true) == 3u);
        assert(effBlend == kGlassBlendSrcAlpha);

        uint8_t buf[16]{};
        WriteDrawInfo(buf, 2u);
        uint32_t outWords[4]{};
        std::memcpy(outWords, buf, sizeof(outWords));
        assert(outWords[0] == 0u && outWords[1] == 0u && outWords[2] == 0u && outWords[3] == 2u);

        const std::string baseOut = "void main() {\n    vec4 o_color[4];\n@@UI_MASK@@#ifdef OUT0\n    o_c0 = o_color[0];\n#endif\n}\n";
        std::string glassGlsl = baseOut;
        assert(PatchPixelShaderGlsl(glassInfo, glassGlsl));
        assert(glassGlsl.find("sbGlassFix") != std::string::npos);
        assert(glassGlsl.find("u.drawInfo[3].w") != std::string::npos);
        assert(glassGlsl.find("@@UI_MASK@@#ifdef OUT0") != std::string::npos);
        const std::string glassOnce = glassGlsl;
        assert(!PatchPixelShaderGlsl(glassInfo, glassGlsl));
        assert(glassGlsl == glassOnce);

        std::string dedicatedGlsl =
            "void main() {\n"
            "    vec4 o_color[4];\n"
            "    vec4 r[8];\n"
            "    {\n"
            "        vec4 tdata = texture(t2d_0, vec2(r[0].x, r[0].y), fetchLodBias(0u));\n"
            "        r[2].w = tdata.w;\n"
            "    }\n"
            "    {\n"
            "        vec4 tdata = texture(t2d_1, vec2(r[3].z, r[3].w), fetchLodBias(1u));\n"
            "        r[1].x = tdata.x;\n"
            "    }\n"
            "@@UI_MASK@@#ifdef OUT0\n"
            "    o_c0 = o_color[0];\n"
            "#endif\n"
            "}\n";
        assert(PatchPixelShaderGlsl(dedicatedGlassInfo, dedicatedGlsl));
        assert(dedicatedGlsl.find("vec4 sbGlassDiffuse = vec4(0.45);") != std::string::npos);
        assert(dedicatedGlsl.find("sbGlassDiffuse = tdata;") != std::string::npos);
        assert(dedicatedGlsl.find("vec4 sbTex1 = texture(t2d_1, vec2(r[3].z, r[3].w), fetchLodBias(1u));") != std::string::npos);
        assert(dedicatedGlsl.find("vec4 tdata = (u.drawInfo[3].w != 0u) ? vec4(0.0) : sbTex1;") != std::string::npos);
        assert(dedicatedGlsl.find("sbGlassFix") != std::string::npos);
        assert(dedicatedGlsl.find("sbPaneMask") != std::string::npos);
        assert(dedicatedGlsl.find("sbBorderColor") != std::string::npos);
        const std::string dedicatedOnce = dedicatedGlsl;
        assert(!PatchPixelShaderGlsl(dedicatedGlassInfo, dedicatedGlsl));
        assert(dedicatedGlsl == dedicatedOnce);

        std::string untouched = baseOut;
        assert(!PatchPixelShaderGlsl(nonGlass, untouched));
        assert(untouched == baseOut);
    }
}

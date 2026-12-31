// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/shader_translator.h>
#include <gpu/motion_blur_spread.h>
#include <video/post_grade.h>
#include <gpu/skeletal_shader.h>
#include <cstring>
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

    // Live whole-picture Yellow Filter and Color Saturation grading (video/post_grade.h).
    {
        using namespace video::post_grade;
        const LiveParams defParams = MakeLiveParams(100, 100);
        assert(defParams.saturation == 1.0f && defParams.yellowFilter == 1.0f);
        assert(!NeedsPass(defParams));

        const LiveParams clamped = MakeLiveParams(-20, 260);
        assert(clamped.saturation == 0.0f && clamped.yellowFilter == 2.0f);
        assert(NeedsPass(clamped));
        assert(defParams != clamped);
        assert(NeedsPass(MakeLiveParams(100, 95)));
        assert(NeedsPass(MakeLiveParams(105, 100)));

        const std::string cs(kComputeGlsl);
        assert(cs.find("rgba8") != std::string::npos);
        assert(cs.find("texelFetch(src, pix, 0)") != std::string::npos);
        assert(cs.find("float sbSat = p.saturation;") != std::string::npos);
        assert(cs.find("float sbYellow = p.yellowFilter;") != std::string::npos);
        assert(cs.find("imageStore(dst, pix, vec4(sbRgb, texel.a));") != std::string::npos);
    }
}

// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
#include <gpu/shader_translator.h>
#include <gpu/motion_blur_spread.h>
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
}

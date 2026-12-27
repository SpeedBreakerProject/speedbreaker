// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Android only (included under __ANDROID__ by renderer.cpp and presenter.cpp,
// and by tests/tiler_passes_test.cpp): cheaper ways for a tile GPU (the Pixel
// 7 Pro's Mali-G710) to draw the same picture. Each change has its own switch
// and "alt" for an A/B in one run (on in odd 120-frame windows, as
// NFSMW_SHADOW_DEFER=alt). NFSMW_BLOOM_HALF and NFSMW_POST_AA_FRAG are on by
// default (kBloomHalfDefault, kPostAaFragDefault: measured below), the others
// off unless their variable says otherwise:
//   NFSMW_PASS_SUBMIT  (renderer.cpp) a submit made only to keep the GPU fed
//                      (after 128 draws or after a ring batch, to a GPU with
//                      fewer than two submissions) waits for the open render
//                      pass to end, so the pass is not split: a split stores
//                      the pass's attachments and loads them again (the scene
//                      at 1280x720: 8.3 MB each way; a shadow map: 12.8 MB).
//                      It goes at the next point between passes (after a
//                      resolve or an upload) if the GPU still wants it. A
//                      guest that waits on recorded work (the write watch, a
//                      register wait), the ring running full and the command
//                      processor's idle loop still submit at once.
//   NFSMW_BLOOM_HALF   (renderer.cpp) NFSMW_BLOOM=fill's first pass reads each
//                      tap's 4x4 texels as one bilinear read of a half-size
//                      image (each texel the 2x2 mean of the scene's, made by
//                      one compute pass) instead of four reads of the scene.
//   NFSMW_SHADOW_CARRY (renderer.cpp) the sun map's second pass (the cars
//                      drawn over the world's depth) goes on in a fresh image
//                      instead of running the world map's deferred resolve
//                      first (a compute pass: 10 MB read, 20 MB written): the
//                      stencil is copied (2.6 MB), the pass loads only that,
//                      and its first draw writes the world's depth into the
//                      tile from the lent image (the texel itself). Both maps
//                      then stay deferred, as NFSMW_SHADOW_COPY=1 leaves them.
//   NFSMW_POST_AA_FRAG (presenter.cpp) the presenter's anti-aliasing as a
//                      fragment pass into a colour attachment instead of a
//                      compute pass into a storage image: the same shader
//                      text, so the same arithmetic; the attachment can be
//                      compressed (AFBC) and the fragment work stays in one
//                      queue.
#pragma once

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace gpu::tiler
{
    // A switch's value: 0 (off), a level (1, 2, ...), and alt (0 and that
    // level in turn, kAltWindow frames each).
    struct Switch
    {
        uint32_t level = 0;
        bool alt = false;
    };

    inline constexpr uint32_t kAltWindow = 120;  // a [perf] window

    // The defaults (their variables win). Measured on the Pixel 7 Pro
    // (2026-12-09; the scripted race at Frame Rate 60, 1x,
    // 112-136 s, cpu/efficiency_android.h's defaults on):
    //   NFSMW_BLOOM_HALF   in-run alternations -0.79, -1.30 ms of GPU work a
    //                      frame at 848 MHz; its taps against fill's on the GPU
    //                      (NFSMW_BLOOM_HALF_VERIFY, 4.2 G taps): one float step
    //                      apart at most (5.96e-8);
    //   NFSMW_POST_AA_FRAG the presenter's post-processing -0.2 to -0.4 ms at 848;
    //                      its picture against the compute pass's
    //                      (NFSMW_POST_AA_FRAG_VERIFY, 4.5 G texels): 0 differ;
    //   both, own runs four a side: GPU work + post-processing 25.45 -> 22.85 ms
    //   a frame at 848 MHz, 33.9 -> 36.0 fps.
    // NFSMW_SHADOW_CARRY (no gain: it costs what the resolve did) and
    // NFSMW_PASS_SUBMIT (in the race nothing to hold) stay off.
    inline constexpr Switch kBloomHalfDefault{ 1, false };
    inline constexpr Switch kPostAaFragDefault{ 1, false };

    // "0"/"off" -> 0; "1"/"on" -> 1; a digit 2-9 -> that level; "alt" -> 1
    // in turn; "alt<n>" -> level n in turn. False (and `out` left) for
    // anything else; unset is `fallback`.
    inline bool ParseSwitch(const char* text, Switch& out, Switch fallback = {})
    {
        if (!text)
        {
            out = fallback;
            return true;
        }
        if (!strcmp(text, "0") || !strcmp(text, "off"))
        {
            out = {};
            return true;
        }
        if (!strcmp(text, "on"))
        {
            out = { 1, false };
            return true;
        }
        if (text[0] >= '1' && text[0] <= '9' && text[1] == 0)
        {
            out = { uint32_t(text[0] - '0'), false };
            return true;
        }
        if (!strncmp(text, "alt", 3) && (text[3] == 0 || (text[3] >= '1' && text[3] <= '9' && text[4] == 0)))
        {
            out = { text[3] ? uint32_t(text[3] - '0') : 1u, true };
            return true;
        }
        return false;
    }

    // NFSMW_<name>'s switch, the unknown value logged and `fallback` kept.
    inline Switch SwitchFromEnv(const char* name, Switch fallback = {})
    {
        const char* v = std::getenv(name);
        Switch s{};
        if (!ParseSwitch(v, s, fallback))
        {
            fprintf(stderr, "[tiler] %s=%s ignored (0, 1-9, alt or alt<n>)\n", name, v);
            s = fallback;
        }
        return s;
    }

    // The level for frames in the window holding `frame` (0 when off): alt
    // runs the level in odd windows, as NFSMW_SHADOW_DEFER=alt does.
    constexpr uint32_t LevelAt(Switch s, uint64_t frame)
    {
        return s.alt ? ((frame / kAltWindow) % 2 ? s.level : 0u) : s.level;
    }

    // ---------------------------------------------------------------------
    // NFSMW_PASS_SUBMIT: the renderer's submit reasons (renderer.cpp's
    // s_submitWhy: 3 SubmitIfIdle after a ring batch, 8 after a draw to a
    // starving GPU) that wait for the open pass's end. Every other reason
    // (1 the ring full, 2 Submit for a guest that waits, 4 the idle loop's
    // SubmitIfDue, 5 Flush, 6 a write to an idle GPU, 7 present, 9 between
    // passes) goes at once, as before.
    constexpr bool HoldsSubmit(uint32_t level, int why, bool passOpen)
    {
        return level && passOpen && (why == 3 || why == 8);
    }

    // ---------------------------------------------------------------------
    // NFSMW_BLOOM_HALF. NFSMW_BLOOM=fill's read of a tap at `uv`
    // (gpu/bloom.h sbBloomBox) is the mean of four bilinear reads one scene
    // texel out on each diagonal. The first pass's taps land on texel
    // corners 4 scene texels apart (its pixel centres at 4i + 2, offsets of
    // +-2 and +-6 texels: the game's constants), so every tap sits on an EVEN
    // corner c, and there the four reads cover the 4x4 texels c-2 .. c+1 with
    // a sixteenth each. A half-size image H of the scene's 2x2 means (H[j] =
    // the mean of texels 2j, 2j+1 on each axis) has a corner at c / 2, and one
    // bilinear read of H there is the mean of H[c/2 - 1], H[c/2]: the same
    // 4x4 texels with the same weights. H gets one texel more on each side
    // (j = -1 and j = W/2), taken with the scene's own clamp-to-edge, so the
    // taps past the scene's edge read exactly what the four reads did: for
    // j <= -1 both 2j and 2j + 1 clamp to texel 0, and H[-1] is texel 0.
    // The result differs only by rounding (the means summed in another
    // order): the build stores H as 32-bit floats.
    //
    // Exact only on even corners and with clamp-to-edge, linear filtering,
    // the base level only and an even size: HalfApplies. (Measured
    // otherwise, tests/tiler_passes_test.cpp shows odd corners differ.)
    constexpr bool HalfApplies(bool clampToEdgeU, bool clampToEdgeV, bool linearMag, bool linearMin, bool baseLevelOnly,
        uint32_t width, uint32_t height)
    {
        return clampToEdgeU && clampToEdgeV && linearMag && linearMin && baseLevelOnly && width >= 2 && height >= 2 &&
               width % 2 == 0 && height % 2 == 0;
    }

    // H's size for a `width` x `height` scene: half, plus a texel on each side.
    constexpr uint32_t HalfSize(uint32_t size) { return size / 2 + 2; }

    // The pass that makes H: one invocation a texel of H (ids 0 .. W/2+1 =
    // half texels -1 .. W/2), one bilinear read of the scene on the corner
    // between its texels 2j and 2j+1 (linear, clamp to edge). Level 1 keeps
    // H in 32-bit floats; level 2 (a measurement: half the bytes) in 16-bit
    // ones, which round a mean to 11 bits (+-2^-12 near 1: a chain texel's
    // 8-bit result may then move by one where it sat that close to a step).
    constexpr bool HalfFloat16(uint32_t level) { return level == 2; }
    inline std::string HalfBuildGlsl(bool float16)
    {
        return std::string(R"(#version 460
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1, )") + (float16 ? "rgba16f" : "rgba32f") + R"() uniform writeonly image2D halfMeans;
layout(push_constant) uniform P { ivec2 size; } p;  // halfMeans'
void main()
{
    ivec2 id = ivec2(gl_GlobalInvocationID.xy);
    if (id.x >= p.size.x || id.y >= p.size.y)
        return;
    // Half texel j = id - 1 covers scene texels 2j and 2j + 1: their corner.
    vec2 corner = vec2(2 * (id - 1) + 1);
    imageStore(halfMeans, id, textureLod(scene, corner / vec2(textureSize(scene, 0)), 0.0));
}
)";
    }

    // NFSMW_BLOOM_HALF_VERIFY=1: after each build, every tap of the first
    // pass (its 320x180 pixels' centres +-2 and +-6 scene texels: the game's
    // constants) read both ways on the GPU, fill's four
    // reads through the scene's own sampler and H's one: how many differ at
    // all, how many would round to another 8-bit value, the largest
    // difference. (At an explicit LOD 0; the draw's own reads minify, with
    // the same linear filter: HalfApplies.)
    inline const char* HalfVerifyGlsl()
    {
        return R"(#version 460
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform sampler2D scene;
layout(set = 0, binding = 1) uniform sampler2D halfMeans;
layout(std430, set = 0, binding = 2) buffer Counts { uint taps, differ, roundDiffer, maxDiffBits; } c;
layout(push_constant) uniform P { uvec2 size; } p;  // the first pass's pixels
const float kOx[4] = float[](-0.0046875, -0.0015625, 0.0015625, 0.0046875);
const float kOy[4] = float[](-0.00833333, -0.00277778, 0.00277778, 0.00833333);
vec4 box(vec2 uv)
{
    vec2 d = 1.0 / vec2(textureSize(scene, 0));
    return 0.25 * (textureLod(scene, uv - d, 0.0) + textureLod(scene, uv + vec2(d.x, -d.y), 0.0) +
        textureLod(scene, uv + vec2(-d.x, d.y), 0.0) + textureLod(scene, uv + d, 0.0));
}
vec4 halfRead(vec2 uv)
{
    vec2 size = vec2(textureSize(halfMeans, 0));
    return textureLod(halfMeans, (uv * (size - 2.0) + 1.0) / size, 0.0);
}
void main()
{
    uvec2 id = gl_GlobalInvocationID.xy;
    if (id.x >= p.size.x || id.y >= p.size.y)
        return;
    vec2 centre = (vec2(id) + 0.5) / vec2(p.size);
    uint differ = 0u, roundDiffer = 0u;
    float worst = 0.0;
    for (int a = 0; a < 4; a++)
        for (int b = 0; b < 4; b++)
        {
            vec2 uv = centre + vec2(kOx[a], kOy[b]);
            vec4 x = box(uv), y = halfRead(uv);
            if (x != y)
                differ++;
            if (any(notEqual(uvec4(round(clamp(x, 0.0, 1.0) * 255.0)), uvec4(round(clamp(y, 0.0, 1.0) * 255.0)))))
                roundDiffer++;
            vec4 d = abs(x - y);
            worst = max(worst, max(max(d.x, d.y), max(d.z, d.w)));
        }
    atomicAdd(c.taps, 16u);
    if (differ != 0u)
        atomicAdd(c.differ, differ);
    if (roundDiffer != 0u)
        atomicAdd(c.roundDiffer, roundDiffer);
    if (worst > 0.0)
        atomicMax(c.maxDiffBits, floatBitsToUint(worst));
}
)";
    }

    // The first pass's read of a tap through H (its slots' reads rewritten,
    // gpu/bloom.h RewriteFetches): `uv` in the scene's terms, moved onto H
    // with its border. H has the base level only, so `bias` changes nothing
    // (as the scene's base-only reads).
    inline const char* HalfReadGlsl()
    {
        return "vec4 sbBloomHalf(sampler2D s, vec2 uv, float bias)\n"
               "{\n"
               "    vec2 size = vec2(textureSize(s, 0));\n"
               "    return texture(s, (uv * (size - 2.0) + 1.0) / size, bias);\n"
               "}\n";
    }

    // ---------------------------------------------------------------------
    // NFSMW_SHADOW_CARRY: the pass's first draw, a full-screen triangle with
    // depth ALWAYS and written: each pixel's depth the lent image's texel
    // (a D32_SFLOAT texel to a D32_SFLOAT attachment: the same float; the
    // map's depths lie in the viewport's [0, 1]). Its image is set 1's, a
    // push descriptor as the game's textures are, in a layout whose set 0 is
    // the game's: a push to set 0 left the Mali driver crashing in the next
    // draw's push to set 1 (the Pixel, 2026-12-09).
    inline const char* CarryVertexGlsl()
    {
        return R"(#version 460
void main()
{
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)";
    }
    inline const char* CarryFragmentGlsl()
    {
        return R"(#version 460
#extension GL_EXT_samplerless_texture_functions : require
layout(set = 1, binding = 0) uniform texture2D carried;
void main()
{
    gl_FragDepth = texelFetch(carried, ivec2(gl_FragCoord.xy), 0).r;
}
)";
    }

    // ---------------------------------------------------------------------
    // NFSMW_POST_AA_FRAG: the presenter's compute anti-aliasing shader
    // (presenter.cpp kAaCs) as a fragment shader, by four edits of its text,
    // so the arithmetic is the same line for line:
    //   - the workgroup size becomes the colour output;
    //   - the storage image's declaration goes;
    //   - the pixel is gl_FragCoord's (a pixel centre: its integer part is
    //     the pixel, as gl_GlobalInvocationID was);
    //   - each imageStore(dst, pix, v) writes v to the output.
    // Empty when any marker isn't found exactly once where it must be (the
    // presenter then keeps the compute pass).
    inline std::string AaFragmentGlsl(const char* computeGlsl)
    {
        std::string s = computeGlsl ? computeGlsl : "";
        auto replaceOnce = [&](const char* from, const char* to) {
            const size_t at = s.find(from);
            if (at == std::string::npos || s.find(from, at + 1) != std::string::npos)
                return false;
            s.replace(at, strlen(from), to);
            return true;
        };
        if (!replaceOnce("layout(local_size_x = 8, local_size_y = 8) in;\n", "layout(location = 0) out vec4 sbAaColor;\n") ||
            !replaceOnce("layout(set = 0, binding = 1, rgba8) uniform writeonly image2D dst;\n", "") ||
            !replaceOnce("ivec2 pix = ivec2(gl_GlobalInvocationID.xy);", "ivec2 pix = ivec2(gl_FragCoord.xy);"))
            return {};
        uint32_t stores = 0;
        const char* kStore = "imageStore(dst, pix, ";
        for (size_t at = s.find(kStore); at != std::string::npos; at = s.find(kStore, at))
        {
            s.replace(at, strlen(kStore), "sbAaStore(");
            stores++;
        }
        if (!stores || s.find("dst") != std::string::npos || s.find("gl_GlobalInvocationID") != std::string::npos)
            return {};
        const size_t mainAt = s.find("void main()");
        if (mainAt == std::string::npos)
            return {};
        s.insert(mainAt, "#define sbAaStore(v) (sbAaColor = (v))\n");
        return s;
    }

    // NFSMW_POST_AA_FRAG_VERIFY=1: both passes run each frame, then this
    // compares their images texel by texel (8-bit values): how many differ
    // and by how many levels at most. (The fragment pass's image is the one
    // scaled.)
    inline const char* AaVerifyGlsl()
    {
        return R"(#version 460
#extension GL_EXT_samplerless_texture_functions : require
layout(local_size_x = 8, local_size_y = 8) in;
layout(set = 0, binding = 0) uniform texture2D computed;
layout(set = 0, binding = 1) uniform texture2D fragment;
layout(std430, set = 0, binding = 2) buffer Counts { uint differ, maxLevels; } c;
layout(push_constant) uniform P { uvec2 size; } p;
void main()
{
    uvec2 id = gl_GlobalInvocationID.xy;
    if (id.x >= p.size.x || id.y >= p.size.y)
        return;
    ivec4 x = ivec4(round(texelFetch(computed, ivec2(id), 0) * 255.0)), y = ivec4(round(texelFetch(fragment, ivec2(id), 0) * 255.0));
    if (x != y)
    {
        atomicAdd(c.differ, 1u);
        ivec4 d = abs(x - y);
        atomicMax(c.maxLevels, uint(max(max(d.x, d.y), max(d.z, d.w))));
    }
}
)";
    }
}

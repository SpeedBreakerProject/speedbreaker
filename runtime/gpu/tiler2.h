// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Android only (included under __ANDROID__ by renderer.cpp, and by
// tests/tiler2_test.cpp): further savings for the Pixel 7
// Pro's Mali-G710, after gpu/tiler_passes.h's. Each has its own switch, with
// that header's values (0, 1-9, alt, alt<n>: "alt" runs off and the level in
// turn, a 120-frame window each, for an A/B in one run), and is off unless
// its variable says otherwise, but NFSMW_RING_SLOT, on by default:
//   NFSMW_SUBMIT_HOLD  The command processor's idle loop (SubmitIfDue)
//                      submits a recording older than NFSMW_SUBMIT_AGE_US
//                      (2 ms) even while the GPU still has two submissions
//                      queued. On a tile GPU a submit in the middle of a render
//                      pass splits it: its attachments are stored and loaded
//                      again (the scene at 1280x720: 8.3 MB each way). With the
//                      switch, while a pass is open and the GPU has two
//                      submissions or more, that submit waits until it has
//                      fewer (or the pass ends). The commands are the same;
//                      only where the submissions end moves. A guest waiting
//                      on recorded work (Submit), Flush, the full ring, a write
//                      to an idle GPU and present still submit at once.
//   NFSMW_RING_SLOT    (ON by default: level 2, kRingSlotDefault)
//                      The upload ring's slot (one per submission: draw
//                      constants, converted indices, vertex snapshots, texture
//                      staging) is 16 MB; a race frame puts ~13-20 MB in it, so
//                      about once a frame it runs full in the middle of a pass:
//                      a submit, a split. Levels 1-4 make the slots 24, 32, 48
//                      and 64 MB (the ring 288, 384, 576 or 768 MB of host
//                      memory instead of 192). The ring is allocated at the
//                      level's size; alt fills the slots to 16 MB and to the
//                      level's size in turn.
//   NFSMW_PRE_ROTATE   (presenter.cpp) The swapchain is made in the panel's
//                      own orientation (portrait, preTransform = the surface's
//                      current ROTATE_90 or ROTATE_270) and the presenter draws
//                      the landscape picture into it turned a quarter: its
//                      full-screen triangle's corners turned (the vertex
//                      shader, specialization constant 0), its viewports,
//                      scissors and render areas turned (RotateRect), the
//                      pixel coordinates a fragment shader reads turned back
//                      (FragCoordGlsl), the overlay UI's vertices and clip
//                      rectangles turned (ui.cpp). Without it the compositor
//                      composes the game's layer on the GPU every frame
//                      (dumpsys SurfaceFlinger: CLIENT composition, ROT_90):
//                      ~0.6 ms of GPU time a frame on the Pixel 7 Pro (dumpsys
//                      gpu --gpuwork, uid 1000). SDR only (with HDR, as
//                      before); FSR 1's RCAS pass is not turned (bicubic is
//                      drawn instead, logged); the cover check and the present
//                      check diagnostics are skipped. NFSMW_PRE_ROTATE_VERIFY=1:
//                      every 60th picture is drawn again unturned into an
//                      image of its own and compared pixel by pixel (the
//                      [tiler] line).
//   NFSMW_CONST_RING   (renderer.cpp; the command processor's proposal 9, both
//                      sides) Level 1: every translated shader reads its draw's
//                      constants (the XenosConstants block: u.c, u.fetch,
//                      u.bools, u.loops) from the ring's storage buffer at the
//                      draw's ring offset (push constant constRing, set for
//                      every draw) instead of the uniform buffer at the set-0
//                      dynamic offset: the same bytes (RingConstantsGlsl), so
//                      the same values; the GPU side measured alone. Level 2:
//                      also set 0 bound once (dynamic offset 0) instead of
//                      again for each draw's new offset (~3,600 binds a
//                      frame, the driver's resource tables each time). No alt
//                      (the shaders differ): own runs.
// And measurements, NOT the same picture or not the game's normal frames:
//   NFSMW_FP16_PROBE=1 every translated pixel shader compiled with "precision
//                      mediump float" (its floats RelaxedPrecision: Mali runs
//                      them as 16-bit floats where it can, at twice the rate):
//                      what 16-bit floats could save at most, as an upper
//                      bound; texture coordinates and depth included, so the
//                      picture is not the game's. Never a default.
//   NFSMW_CUBE_PAIRS=<frame> (with NFSMW_CUBE_AA=alt) the six frames after
//                      <frame> draw the car's environment cube ss, ss, msaa,
//                      msaa, ss, ss (CubePairMode), and each one's cube faces
//                      (its resolves from the cube's surface) and its front
//                      buffer are written from guest memory, once the GPU has
//                      made them, to <external files>/cubepairs/: neighbouring
//                      frames of a still scene (the countdown) both ways, and
//                      the same way twice as the baseline.
// And a diagnostic: NFSMW_PASS_PROFILE's lines name the submits before each
// pass by their reason (renderer.cpp's s_submitWhy).
#pragma once

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>

#include "tiler_passes.h"

namespace gpu::tiler2
{
    // NFSMW_SUBMIT_HOLD: whether the idle loop's submit waits (an open pass,
    // the GPU with `depth` submissions or more).
    constexpr bool HoldsDue(uint32_t level, bool passOpen, size_t inFlight, uint32_t depth)
    {
        return level && passOpen && inFlight >= depth;
    }

    // NFSMW_RING_SLOT's default on Android: level 2, 32 MB slots (the variable
    // wins; =0: 16 MB as before). Measured on the Pixel 7 Pro
    // (2026-12-11; the scripted race at Frame Rate 60, 1x, 112-136 s):
    //   own runs four a side (order reversed each round): GPU work 20.38 ->
    //   19.80 ms a frame at 848 MHz, 37.7 -> 39.0 fps, 21.2 -> 19.4 passes and
    //   5.2 -> 3.4 submits a frame, the command processor 20.0 -> 18.9 ms;
    //   three in-run alternations: -0.6 ms at 848 pooled, +1.8 fps, -1.6
    //   passes. The same commands (only where submissions end): the same
    //   picture. The ring takes 384 MB of host memory instead of 192 (the
    //   test app's PSS 3.32 -> 3.53 GB in the race).
    inline constexpr gpu::tiler::Switch kRingSlotDefault{ 2, false };

    // NFSMW_RING_SLOT: a ring slot's size for a level (0: 16 MB, as before).
    inline constexpr uint64_t kRingSlotBase = 16ull << 20;
    constexpr uint64_t RingSlotBytes(uint32_t level)
    {
        return level == 0 ? kRingSlotBase : level == 1 ? 24ull << 20 : level == 2 ? 32ull << 20 : level == 3 ? 48ull << 20 : 64ull << 20;
    }

    // NFSMW_PASS_PROFILE: s_submitWhy's reasons by index (renderer.cpp:
    // 1 ring full, 2 Submit, 3 SubmitIfIdle, 4 SubmitIfDue, 5 Flush, 6 a
    // write to an idle GPU, 7 present, 8 after a draw to a starving GPU, 9
    // between passes to one).
    inline constexpr const char* kSubmitWhyNames[10] = { "other", "ring", "guest", "batch", "due", "flush", "write", "present", "draw",
        "between" };

    // NFSMW_FP16_PROBE: `glsl` with "precision mediump float;" after its last
    // #extension line (or its #version line): every float it declares after
    // that is RelaxedPrecision. Unchanged if it has neither.
    inline std::string MediumFloats(std::string glsl)
    {
        size_t at = glsl.rfind("\n#extension ");
        if (at == std::string::npos)
            at = glsl.rfind("#version ", 0) == 0 ? 0 : std::string::npos;
        else
            at++;
        if (at == std::string::npos)
            return glsl;
        const size_t end = glsl.find('\n', at);
        if (end == std::string::npos)
            return glsl;
        glsl.insert(end + 1, "precision mediump float;\n");
        return glsl;
    }

    // NFSMW_PRE_ROTATE: the quarter turns (clockwise) for the surface's
    // current transform (VK_SURFACE_TRANSFORM_ROTATE_90_BIT_KHR = 2,
    // ROTATE_270 = 8): 1, 3, or 0 (none: as before; also with the switch off).
    constexpr uint32_t PreRotation(bool on, uint32_t currentTransform)
    {
        return !on ? 0u : currentTransform == 2u ? 1u : currentTransform == 8u ? 3u : 0u;
    }

    // A rectangle of the landscape picture (W x H pixels) where it lands in
    // the turned image (H x W): pixel (x, y) goes to (H - 1 - y, x) at one
    // turn, to (y, W - 1 - x) at three.
    struct Rect
    {
        int32_t x = 0, y = 0;
        uint32_t w = 0, h = 0;
        constexpr bool operator==(const Rect&) const = default;
    };
    constexpr Rect RotateRect(uint32_t rot, uint32_t W, uint32_t H, Rect r)
    {
        return rot == 1 ? Rect{ int32_t(H) - r.y - int32_t(r.h), r.x, r.h, r.w }
            : rot == 3 ? Rect{ r.y, int32_t(W) - r.x - int32_t(r.w), r.h, r.w }
                       : r;
    }
    // A pixel, as RotateRect turns its rectangle.
    constexpr void RotatePixel(uint32_t rot, uint32_t W, uint32_t H, uint32_t x, uint32_t y, uint32_t& ox, uint32_t& oy)
    {
        ox = rot == 1 ? H - 1 - y : rot == 3 ? y : x;
        oy = rot == 1 ? x : rot == 3 ? W - 1 - x : y;
    }
    // A point (continuous coordinates, a pixel's centre at +0.5): one turn
    // (x, y) -> (H - y, x), three (y, W - x); the pixel centres go where
    // RotatePixel sends their pixels.
    constexpr void RotatePoint(uint32_t rot, float W, float H, float x, float y, float& ox, float& oy)
    {
        ox = rot == 1 ? H - y : rot == 3 ? y : x;
        oy = rot == 1 ? x : rot == 3 ? W - x : y;
    }

    // The presenter's full-screen triangle (kFullscreenVs) with its corners
    // turned: clip (x, y) -> (-y, x) at one turn, (y, -x) at three; uv as
    // before. Specialization constant 0: the turns (0: kFullscreenVs's own
    // positions).
    inline const char* RotatedFullscreenVsGlsl()
    {
        return R"(#version 460
layout(constant_id = 0) const int kSbRot = 0;
layout(location = 0) out vec2 uv;
void main()
{
    vec2 p = vec2((gl_VertexIndex << 1) & 2, gl_VertexIndex & 2);
    uv = p;
    vec2 c = p * 2.0 - 1.0;
    gl_Position = vec4(kSbRot == 1 ? vec2(-c.y, c.x) : kSbRot == 3 ? vec2(c.y, -c.x) : c, 0.0, 1.0);
}
)";
    }

    // A fragment shader's text with every gl_FragCoord.xy read as the
    // landscape picture's pixel coordinates (sbLandscape: one turn (fc.y,
    // H - fc.x), three (W - fc.y, fc.x); exact: half-integers under 2^23),
    // specialization constants 0 (turns), 1 (W), 2 (H) declared before
    // the function holding its main (scaleMain in a tone variant). Empty if
    // it has no main.
    inline std::string FragCoordGlsl(std::string glsl)
    {
        for (size_t at = glsl.find("gl_FragCoord.xy"); at != std::string::npos; at = glsl.find("gl_FragCoord.xy", at + 28))
            glsl.replace(at, 15, "sbLandscape(gl_FragCoord.xy)");
        size_t main = glsl.find("void scaleMain()");
        if (main == std::string::npos)
            main = glsl.find("void main()");
        if (main == std::string::npos)
            return {};
        glsl.insert(main, "layout(constant_id = 0) const int kSbRot = 0;\nlayout(constant_id = 1) const int kSbW = 0;\n"
                          "layout(constant_id = 2) const int kSbH = 0;\n"
                          "vec2 sbLandscape(vec2 fc) { return kSbRot == 1 ? vec2(fc.y, float(kSbH) - fc.x) : kSbRot == 3 ? "
                          "vec2(float(kSbW) - fc.y, fc.x) : fc; }\n");
        return glsl;
    }

    // NFSMW_CONST_RING: `glsl` (a translated shader, ShaderCommonGlsl's
    // header) with each read of the XenosConstants block made a read of the
    // ring at the draw's constants: u.c[i] -> sbRingC(i) (vec4 i), u.fetch,
    // u.bools, u.loops [i][j] -> sbRingU(base + i, j) (their vec4s at 512,
    // 560, 562: renderer.cpp's kConstantsSize layout), the two functions
    // after the push constants' block. Empty if a read isn't whole brackets
    // or the block isn't found.
    inline std::string RingConstantsGlsl(const std::string& glsl)
    {
        const size_t pcEnd = glsl.find("} pc;\n");
        if (pcEnd == std::string::npos)
            return {};
        std::string out;
        out.reserve(glsl.size() + 1024);
        // The bracketed expression starting at `open` ('['): its text and the index past its ']'.
        auto bracket = [&](size_t open, std::string& inner) -> size_t {
            int depth = 0;
            for (size_t k = open; k < glsl.size(); k++)
            {
                if (glsl[k] == '[')
                    depth++;
                else if (glsl[k] == ']' && --depth == 0)
                {
                    inner = glsl.substr(open + 1, k - open - 1);
                    return k + 1;
                }
            }
            return std::string::npos;
        };
        struct Field { const char* name; uint32_t base; };
        static constexpr Field kFields[4] = { { "u.c[", 0 }, { "u.fetch[", 512 }, { "u.bools[", 560 }, { "u.loops[", 562 } };
        size_t pos = 0;
        while (pos < glsl.size())
        {
            size_t best = std::string::npos;
            const Field* field = nullptr;
            for (const Field& f : kFields)
            {
                const size_t at = glsl.find(f.name, pos);
                // (an identifier ending in "u" before it isn't the block: "menu.c[")
                if (at != std::string::npos && at < best &&
                    (at == 0 || !(isalnum(static_cast<unsigned char>(glsl[at - 1])) || glsl[at - 1] == '_' || glsl[at - 1] == '.')))
                {
                    best = at;
                    field = &f;
                }
            }
            if (!field)
            {
                out.append(glsl, pos, std::string::npos);
                break;
            }
            out.append(glsl, pos, best - pos);
            std::string first, second;
            size_t next = bracket(best + strlen(field->name) - 1, first);
            if (next == std::string::npos)
                return {};
            if (field->base == 0)
                out += "sbRingC(uint(" + first + "))";
            else
            {
                if (next >= glsl.size() || glsl[next] != '[')
                    return {};
                next = bracket(next, second);
                if (next == std::string::npos)
                    return {};
                out += "sbRingU(" + std::to_string(field->base) + "u + uint(" + first + "), uint(" + second + "))";
            }
            pos = next;
        }
        const size_t at = out.find("} pc;\n");
        if (at == std::string::npos)
            return {};
        out.insert(at + 6,
            "vec4 sbRingC(uint i) { uint w = (pc.constRing >> 2) + i * 4u; return uintBitsToFloat(uvec4(g_ring[w], g_ring[w + 1u], "
            "g_ring[w + 2u], g_ring[w + 3u])); }\n"
            "uint sbRingU(uint v, uint k) { return g_ring[(pc.constRing >> 2) + v * 4u + k]; }\n");
        return out;
    }

    // NFSMW_CONST_RING: whether `glsl` reads the XenosConstants block at all
    // (an empty pixel shader doesn't: nothing for RingConstantsGlsl to turn).
    inline bool ReadsConstantBlock(const std::string& glsl)
    {
        for (const char* name : { "u.c[", "u.fetch[", "u.bools[", "u.loops[" })
            if (glsl.find(name) != std::string::npos)
                return true;
        return false;
    }

    // NFSMW_CUBE_PAIRS=<first>: the cube's mode for `frame` (1 ss, 2 msaa),
    // 0 outside the six frames after `first`.
    constexpr int CubePairMode(uint64_t first, uint64_t frame)
    {
        constexpr int kOrder[6] = { 1, 1, 2, 2, 1, 1 };
        return frame > first && frame - first <= 6 ? kOrder[frame - first - 1] : 0;
    }
}

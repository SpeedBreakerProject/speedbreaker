// SpeedBreaker. GPL-3.0-or-later (see COPYING).
//
// A resolve (the game copies an EDRAM target into guest memory, and we store
// it into the texture made from that memory too) runs a compute shader that
// can do every one of them (renderer.cpp's kResolveGlsl): formats of 8 to 64
// bits, sources above and below 1x, four endiannesses, any origin. The chip
// pays for all of it at each pixel: on Intel's UHD 620 the 23 resolves of a
// race picture took 5.9 of its 28.6 ms, and 0.7 with one 8x8 group each, so
// it's the shader, not the switch from drawing to computing or its barriers.
//
// A picture has five to eight kinds of them. So each kind gets a pipeline of its
// own, from the same shader with the kind's values written into its text in
// place of the push constants, and the compiler drops the rest. It stores the
// words the general one stores: tests/resolve_case_test.cpp runs both on this
// machine's GPU, and with --time measures them. Microseconds a resolve, all of
// it -> its own values:
//                      1280x720, memory   256x256, memory   1280x720 at 2x,
//                      and texture        and texture       scaled memory too
//   M1 Pro                  164 ->  61        117 -> 23          406 ->  154
//   Steam Machine            43 ->  29          6 ->  5          149 ->   57
//   Steam Frame             223 -> 215         26 -> 20         1005 ->  727
//   Intel UHD 620          1090 -> 868         68 -> 39         2988 -> 1868
//   Pixel 7 Pro (Mali)     2473 -> 1174       265 -> 185        4158 -> 2556
//
// Header only.
#pragma once
#include <cctype>
#include <compare>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace gpu::resolve_case
{
    // The resolve shader's push constants (kResolveGlsl's P).
    struct Constants
    {
        int32_t originX, originY;
        uint32_t width, height;
        uint32_t destBase, destPitch;
        uint32_t format, endian;
        uint32_t flags;  // bit 0: swap red/blue; bit 1: depth source
        float expScale;
        uint32_t srcWidth, srcHeight;
        int32_t srcOriginX, srcOriginY;  // host pixels
        uint32_t scaleX, scaleY;         // host pixels per guest pixel in the source (/ the pipeline's SB_DEN_X, SB_DEN_Y)
        uint32_t scaledWrite, slotWords; // also write the samples to the scaled memory
        // A texel axis's (SB_TEXEL_X, SB_TEXEL_Y) denominator, and the
        // rectangle's first pixel in the source target in guest pixels
        // (r + the tile shift), which its host pixels count from.
        uint32_t denX, denY;
        int32_t srcGuestX, srcGuestY;
        // Also store into a cached direct texture (binding 4), as its
        // untile would have from the words (see Resolve); texX, texY:
        // where the destination's texel 0,0 is in it (NFSMW_FUSE_PARTIAL,
        // NFSMW_DIRECT_CUBE; pushed only with either, see s_resolvePush).
        uint32_t texWrite, texEndian, texConvert, texWidth, texHeight;
        uint32_t texX, texY;
        // A scaled resolve's samples also into a cached scaled texture
        // (binding 5), where its untile would have put them (see
        // Resolve): hostX, hostY: the destination's texel 0,0 in it; its
        // guest size, endianness, and format conversion. Pushed (and in
        // the shader: SCALED_FUSE) only to pipelines of scaled sources.
        uint32_t hostWrite, hostX, hostY, hostWidth, hostHeight, hostEndian, hostConvert;
    };
    static_assert(sizeof(Constants) == 36 * 4);

    // What a pipeline is made for: the constants that decide which work a
    // resolve has, not where it is or how large.
    struct Case
    {
        uint32_t format = 0, endian = 0, flags = 0;
        uint32_t expOne = 1;  // expScale is 1 (else it stays a push constant)
        uint32_t scaleX = 1, scaleY = 1, scaledWrite = 0;
        uint32_t texWrite = 0, texEndian = 0, texConvert = 0;
        uint32_t hostWrite = 0, hostEndian = 0, hostConvert = 0;
        auto operator<=>(const Case&) const = default;
    };

    inline Case CaseOf(const Constants& c)
    {
        Case k;
        k.format = c.format;
        k.endian = c.endian;
        k.flags = c.flags;
        k.expOne = c.expScale == 1.0f;
        k.scaleX = c.scaleX;
        k.scaleY = c.scaleY;
        k.scaledWrite = c.scaledWrite;
        // (What a texture that isn't there would be like makes no case.)
        k.texWrite = c.texWrite;
        k.texEndian = c.texWrite ? c.texEndian : 0;
        k.texConvert = c.texWrite ? c.texConvert : 0;
        k.hostWrite = c.hostWrite;
        k.hostEndian = c.hostWrite ? c.hostEndian : 0;
        k.hostConvert = c.hostWrite ? c.hostConvert : 0;
        return k;
    }

    // Whether this resolve's own pipeline runs in rows (SB_ROWS in the shader:
    // 64 threads in a row, in the order of their words in guest memory) rather
    // than in squares of 8x8 pixels. On Intel's UHD 620 that takes a large
    // copy into both memory and a texture from 942 to 868 us, a depth one from
    // 814 to 605; small ones and those with one destination are up to a sixth
    // slower. The other chips measured are slower with it, or the same.
    inline bool InRows(const Constants& c, uint32_t bppLog2, bool sourceAt1x, bool intel)
    {
        return intel && sourceAt1x && bppLog2 == 2 && c.texWrite && !(c.flags & 4u) && uint64_t(c.width) * c.height >= 512 * 1024;
    }

    // Whether each kind gets a pipeline of its own (env: NFSMW_RESOLVE_CASES).
    // On Android only on ARM's chips: with them a Pixel 7 Pro's (Mali-G710)
    // race picture takes a sixth fewer of its cycles. The other makers' chips
    // and compilers haven't been measured there, and a PowerVR's would build
    // them while the game waits (renderer.cpp's s_pipelineThreads).
    constexpr bool OwnPipelines(const char* env, bool android, uint32_t vendorID)
    {
        return env ? env[0] == '1' : !android || vendorID == 0x13B5;
    }

    // `shader` (kResolveGlsl) with p.<name> replaced by the case's value;
    // `scaled`: for a pipeline of scaled sources (SCALED_FUSE: only there the
    // scaled texture's constants exist). `replaced`, if given, counts them by
    // name (the test: none is missed when the shader's constants are renamed).
    inline std::string WithCase(std::string_view shader, const Case& c, bool scaled,
        std::vector<std::pair<std::string, int>>* replaced = nullptr)
    {
        std::string text(shader);
        auto word = [](char ch) { return std::isalnum(static_cast<unsigned char>(ch)) || ch == '_'; };
        auto put = [&](const char* name, const std::string& value) {
            const std::string from = std::string("p.") + name;
            int n = 0;
            for (size_t at = text.find(from); at != std::string::npos; at = text.find(from, at))
            {
                const bool whole = (at == 0 || (!word(text[at - 1]) && text[at - 1] != '.')) &&
                    (at + from.size() == text.size() || !word(text[at + from.size()]));
                if (whole)
                {
                    text.replace(at, from.size(), value);
                    n++;
                }
                at += whole ? value.size() : from.size();
            }
            if (replaced)
                replaced->push_back({ name, n });
        };
        auto number = [&](const char* name, uint32_t v) { put(name, std::to_string(v) + "u"); };
        number("format", c.format);
        number("endian", c.endian);
        number("flags", c.flags);
        if (c.expOne)
            put("expScale", "1.0");
        number("scale.x", c.scaleX);
        number("scale.y", c.scaleY);
        number("scaledWrite", c.scaledWrite);
        number("texWrite", c.texWrite);
        number("texEndian", c.texEndian);
        number("texConvert", c.texConvert);
        if (scaled)
        {
            number("hostWrite", c.hostWrite);
            number("hostEndian", c.hostEndian);
            number("hostConvert", c.hostConvert);
        }
        return text;
    }
}

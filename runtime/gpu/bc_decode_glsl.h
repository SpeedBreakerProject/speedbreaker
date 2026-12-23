// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// BC (DXT) decoding in the untile pass, for a GPU without
// textureCompressionBC (Mali, most Android phones): the guest's DXT1, DXT2/3,
// DXT4/5 and DXN textures are decoded to RGBA8 (DXN: RG8) as they are
// untiled, instead of being copied as BC1/2/3/5 blocks. renderer.cpp picks
// it per format, on Android, when the device can't sample the BC format
// (BcDecode, BcSampled); where it can, the blocks are copied as before.
// Other systems never include this header: their untile shader is
// unchanged.
//
// GLSL_BC_DECODE and GLSL_BC_UNTILE are spliced into renderer.cpp's
// kUntileGlsl by SpliceBcDecode (below). Each function takes a block's words as
// the untile reads them (after the endian swap: the little-endian words of
// the BC block) and returns texel i (0-15, row-major in the 4x4 block).
// tests/bc_decode_test.cpp compiles this same text into a compute shader,
// runs it on the device's Vulkan, and compares every texel with a CPU
// decoder written from the format's description (and, where the GPU has
// BC, reports how far its own decoder is from this one).
//
// The arithmetic: 5- and 6-bit endpoints widened with rounding (as the
// untile's 565 conversion: (v * 255 + m / 2) / m, the same as bit
// replication), interpolants truncated: (2 * c0 + c1) / 3, (c0 + c1) / 2,
// ((8 - s) * a0 + (s - 1) * a1) / 7. Hardware decoders differ from each
// other by about a step in the interpolants; the endpoints are exact.
#pragma once

#include <cstring>
#include <string>

#define GLSL_BC_DECODE R"(
uint bcExpand5(uint v) { return (v * 255u + 15u) / 31u; }
uint bcExpand6(uint v) { return (v * 255u + 31u) / 63u; }

uint bcChannel(uint e0, uint e1, uint s, bool four)
{
    if (s == 0u) return e0;
    if (s == 1u) return e1;
    if (four) return s == 2u ? (2u * e0 + e1) / 3u : (e0 + 2u * e1) / 3u;
    return s == 2u ? (e0 + e1) / 2u : 0u;
}

// A BC1 colour block (w0: endpoints c0 | c1 << 16, w1: 2-bit indices) ->
// RGBA8. alwaysFour: BC2/BC3's colour block, four colours whatever the
// endpoints' order; BC1 (DXT1) has three and transparent black when c0 <= c1.
uint bcColor(uint w0, uint w1, uint i, bool alwaysFour)
{
    uint c0 = w0 & 0xFFFFu, c1 = w0 >> 16;
    uint s = (w1 >> (2u * i)) & 3u;
    bool four = alwaysFour || c0 > c1;
    uint r = bcChannel(bcExpand5(c0 >> 11), bcExpand5(c1 >> 11), s, four);
    uint g = bcChannel(bcExpand6((c0 >> 5) & 63u), bcExpand6((c1 >> 5) & 63u), s, four);
    uint b = bcChannel(bcExpand5(c0 & 31u), bcExpand5(c1 & 31u), s, four);
    uint a = (!four && s == 3u) ? 0u : 255u;
    return r | (g << 8) | (b << 16) | (a << 24);
}

// A BC4 block (BC3's alpha, each of BC5's two channels): w0 = a0 | a1 << 8 |
// index bits 0-15, w1 = index bits 16-47, 3 bits a texel -> 8 bits.
uint bcAlpha8(uint w0, uint w1, uint i)
{
    uint a0 = w0 & 0xFFu, a1 = (w0 >> 8) & 0xFFu;
    uint bit = 16u + 3u * i;
    uint s;
    if (bit + 3u <= 32u) s = (w0 >> bit) & 7u;
    else if (bit >= 32u) s = (w1 >> (bit - 32u)) & 7u;
    else s = ((w0 >> bit) | (w1 << (32u - bit))) & 7u;
    if (s == 0u) return a0;
    if (s == 1u) return a1;
    if (a0 > a1) return ((8u - s) * a0 + (s - 1u) * a1) / 7u;
    if (s == 6u) return 0u;
    if (s == 7u) return 255u;
    return ((6u - s) * a0 + (s - 1u) * a1) / 5u;
}

// BC2's explicit alpha: 4 bits a texel (w0 texels 0-7, w1 8-15) -> 8 bits.
uint bcAlpha4(uint w0, uint w1, uint i)
{
    uint v = (i < 8u ? (w0 >> (4u * i)) : (w1 >> (4u * (i - 8u)))) & 15u;
    return v * 17u;
}

// A whole block's texel i. kind: 5 BC1, 6 BC2, 7 BC3 -> RGBA8 (a word);
// 8 BC5 -> RG8 (the low 16 bits). w: the block's words (BC1 uses two).
uint bcTexel(uint kind, uvec4 w, uint i)
{
    if (kind == 5u) return bcColor(w.x, w.y, i, false);
    if (kind == 8u) return bcAlpha8(w.x, w.y, i) | (bcAlpha8(w.z, w.w, i) << 8);
    uint a = kind == 6u ? bcAlpha4(w.x, w.y, i) : bcAlpha8(w.x, w.y, i);
    return (bcColor(w.z, w.w, i, true) & 0x00FFFFFFu) | (a << 24);
}
)"

// The untile's decode of one BC block (gx, gy) into its 4 texel rows of the
// staging buffer (dstRowWords: a texel row's words, RGBA8; BC5 RG8), first
// in main() after `row` is known. The image-store variant (TO_IMAGE) never
// takes a BC format.
#define GLSL_BC_UNTILE R"(#ifndef TO_IMAGE
    if (p.convert >= 5u)
    {
        if (gx >= p.width) return;
        uint a = addr(gx, gy);
        uvec4 w = uvec4(word(a), word(a + 4u), 0u, 0u);
        if (p.convert != 5u) { w.z = word(a + 8u); w.w = word(a + 12u); }
        for (uint j = 0u; j < 4u; j++)
        {
            uint rowBase = p.dstWord + (gy * 4u + j) * p.dstRowWords;
            if (p.convert == 8u)
            {
                uint k = j * 4u;
                o_mem[rowBase + gx * 2u] = bcTexel(8u, w, k) | (bcTexel(8u, w, k + 1u) << 16);
                o_mem[rowBase + gx * 2u + 1u] = bcTexel(8u, w, k + 2u) | (bcTexel(8u, w, k + 3u) << 16);
            }
            else
            {
                for (uint i = 0u; i < 4u; i++)
                    o_mem[rowBase + gx * 4u + i] = bcTexel(p.convert, w, j * 4u + i);
            }
        }
        return;
    }
#endif
)"

namespace gpu
{
    // Where SpliceBcDecode puts the two texts in the untile shader: before
    // its main(), and after main's line that computes the staging row.
    // tests/bc_decode_test.cpp checks renderer.cpp's kUntileGlsl has each
    // exactly once.
    constexpr const char* kBcSpliceMain = "\nvoid main()\n";
    constexpr const char* kBcSpliceRow = "    uint row = p.dstWord + gy * p.dstRowWords;\n";

    // The untile shader's text with the BC decode in it; empty if either
    // place isn't there (the shader changed: the caller says so and decodes
    // nothing).
    inline std::string SpliceBcDecode(const std::string& untile)
    {
        size_t fn = untile.find(kBcSpliceMain);
        size_t row = untile.find(kBcSpliceRow);
        if (fn == std::string::npos || row == std::string::npos || row < fn || untile.find(kBcSpliceMain, fn + 1) != std::string::npos ||
            untile.find(kBcSpliceRow, row + 1) != std::string::npos)
            return {};
        std::string out = untile;
        out.insert(row + std::strlen(kBcSpliceRow), GLSL_BC_UNTILE);
        out.insert(fn + 1, GLSL_BC_DECODE);
        return out;
    }
}

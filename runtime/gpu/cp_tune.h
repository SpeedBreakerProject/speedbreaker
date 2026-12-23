// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Android only (included under __ANDROID__ by renderer.cpp and
// command_processor.cpp, and by tests/cp_tune_test.cpp): less work for the
// command processor a draw on the phone (the Pixel 7 Pro's X1 core runs it
// at 1.2-1.6 GHz once warm), the same commands recorded, so the same picture.
// Each change has its own switch, with "alt" for an A/B in one run (on in
// odd 120-frame windows, as gpu/tiler_passes.h's switches; the [cpstats]
// line of NFSMW_CP_STATS says which window ran which):
//   NFSMW_CP_NEON_INDICES  the draw's 16-bit indices searched for 0xFFFF (the
//                          16-bit choice) and converted into the ring eight
//                          or sixteen at a time with NEON, instead of one at
//                          a time: the same values (ConvertIndicesRef is the
//                          rule, and NFSMW_CP_OPT_VERIFY=1 compares every
//                          index with the guest's on the phone).
//   NFSMW_CP_TEXTURE_BITS  the draw's texture slots visited by their mask's
//                          set bits (lowest first) instead of all 96 slot
//                          numbers with a test each: the same slots, in the
//                          same order, so the same descriptors.
//   NFSMW_CP_NEON_REGISTERS a run of register writes (mostly shader
//                          constants: ~600k registers in a heavy frame) turned
//                          from the guest's big-endian dwords into the
//                          register file four at a time with NEON, instead of
//                          one at a time: the same values.
//   NFSMW_CP_CONST_REUSE   a draw whose constants were written again (the
//                          game sets them before every draw) but hold what the
//                          last upload holds (compared byte for byte, in cached
//                          memory: the stages' slots as the shaders' layouts
//                          pack them, the fetch, bool and loop constants), in
//                          the same submission with the same layouts, reads
//                          that upload: no new upload into the ring and no new
//                          set-0 offset to bind.
//   NFSMW_CP_STATIC_VERTICES a small vertex range (up to 64 KB, which every
//                          draw copies into the ring) that the CPU has not
//                          written since the range was first seen is read the
//                          way larger ranges are, from the GPU's copy of guest
//                          memory (synced from the write watch) under the write
//                          watch's guard, instead of being copied again each
//                          draw: the first sight syncs the range's pages and
//                          starts tracking their writes; a range whose pages
//                          are written after that is copied from then on (as
//                          before). The guard holds a CPU store to the pages
//                          until the GPU has read them, as for every larger
//                          range, so the GPU reads the bytes the copy would
//                          have held. NFSMW_CP_STATIC_VERTICES_VERIFY=1
//                          compares the GPU's copy with guest memory at each
//                          such draw, and counts.
//   NFSMW_CP_INDEX_BASE    a draw's indices (in the ring) found through
//                          vkCmdDrawIndexed's firstIndex, with the ring bound
//                          as the index buffer once per command buffer and
//                          index type, instead of the ring bound again at the
//                          indices' offset for every draw: the same indices
//                          read (the offset is 256-aligned, so a whole number
//                          of indices), one Vulkan call a draw fewer.
//   NFSMW_CP_NARROW_COPIES a small vertex range (up to 64 KB, copied into the
//                          ring for every draw) that the vertex shader fetches
//                          by vertex index is copied as the draw's vertices
//                          only: from its lowest index's record to its highest
//                          one's end (with VGT_INDX_OFFSET; the stride or the
//                          fetch's extent, whichever is longer), the rule the
//                          large dynamic ranges already follow under Smooth
//                          Motion (renderer.cpp's narrow). The shader reads
//                          only those records, from the copy: the same bytes.
//                          16-bit indices are scanned with NEON (any count);
//                          others as narrow scans them (up to 4096). Only
//                          ranges of 16 KB or more (kNarrowCopyMin).
//   NFSMW_CP_COPY_REUSE    a draw's vertex snapshot (a small range of guest
//                          memory copied into the ring) taken again in the same
//                          submission with nothing released to the guest since
//                          the first copy (no fence, event, interrupt or
//                          register it reads written; no ring batch ended; no
//                          resolve; no register wait passed; no swap) is read
//                          from the first copy instead: the guest may only
//                          write memory a draw still reads once the command
//                          processor tells it the GPU is past that draw, so the
//                          memory still holds what the first copy took.
//                          NFSMW_CP_COPY_REUSE_VERIFY=1 compares each reused
//                          copy with guest memory at the draw, and counts.
#pragma once

#include <gpu/tiler_passes.h>

#include <algorithm>
#include <cstdint>
#include <cstring>
#if defined(__aarch64__)
#include <arm_neon.h>
#endif

namespace gpu::cptune
{
    using gpu::tiler::Switch;

    // The defaults (their variables win). On: the changes whose in-run
    // alternation on the Pixel 7 Pro (2026-12-10: the
    // scripted race at Frame Rate 60, 1x, the command processor's sampled
    // cycles a frame, each on window against its off neighbours) took cycles
    // off: NFSMW_CP_NEON_INDICES -1.74 Mcycles a frame (sd
    // 0.60, 5 of 5 pairs), NFSMW_CP_TEXTURE_BITS -1.29 (sd 0.46, 5 of 5),
    // NFSMW_CP_INDEX_BASE -0.40 (sd 0.48, 3 of 4; the driver -0.33: 3,950
    // index buffer binds a frame -> 29), NFSMW_CP_NARROW_COPIES -0.66 (sd
    // 1.04, 3 of 5; memmove -0.45 for 2.5 MB a frame not copied, its index
    // scan +0.06), of ~20-25 Mcycles. Off: those that cost as much as they
    // saved or more (NFSMW_CP_NEON_REGISTERS +0.86, NFSMW_CP_CONST_REUSE
    // +1.40, NFSMW_CP_COPY_REUSE +1.31, NFSMW_CP_STATIC_VERTICES +2.9 ms busy
    // with guard stalls).
    inline constexpr Switch kNeonIndicesDefault{ 1, false };
    inline constexpr Switch kTextureBitsDefault{ 1, false };

    inline const Switch& NeonIndices()
    {
        static const Switch s = gpu::tiler::SwitchFromEnv("NFSMW_CP_NEON_INDICES", kNeonIndicesDefault);
        return s;
    }
    inline const Switch& TextureBits()
    {
        static const Switch s = gpu::tiler::SwitchFromEnv("NFSMW_CP_TEXTURE_BITS", kTextureBitsDefault);
        return s;
    }

    // NFSMW_CP_VERIFY=1: each change that is on also runs the way it replaces
    // on the same draw (or register run) and compares the two, counting what
    // differs (NFSMW_CP_NEON_INDICES: the 16-bit choice and every converted
    // index; NFSMW_CP_TEXTURE_BITS: the descriptor writes, binding and image
    // in order; NFSMW_CP_NEON_REGISTERS: the registers written;
    // NFSMW_CP_NARROW_COPIES: the draw's lowest and highest index, against
    // IndexSource::Get one at a time). The reuses have their own
    // (NFSMW_CP_COPY_REUSE_VERIFY, NFSMW_CP_STATIC_VERTICES_VERIFY).
    inline bool Verify()
    {
        static const bool on = [] { const char* v = std::getenv("NFSMW_CP_VERIFY"); return v && v[0] == '1'; }();
        return on;
    }
    struct VerifyCounts
    {
        uint64_t choices = 0, choicesDiffer = 0, conversions = 0, conversionsDiffer = 0, textureDraws = 0, textureDiffer = 0, registerRuns = 0,
            registersDiffer = 0, ranges = 0, rangesDiffer = 0;
    };
    inline VerifyCounts g_verify;
    inline constexpr Switch kNeonRegistersDefault{ 0, false };
    inline const Switch& NeonRegisters()
    {
        static const Switch s = gpu::tiler::SwitchFromEnv("NFSMW_CP_NEON_REGISTERS", kNeonRegistersDefault);
        return s;
    }

    // `count` big-endian dwords from `src` (any alignment) into `dst` in host
    // order (command_processor.cpp's WriteRegistersBulk loop: ByteSwap each).
    inline void SwapWordsRef(uint32_t* dst, const uint8_t* src, uint32_t count)
    {
        for (uint32_t m = 0; m < count; m++)
        {
            uint32_t v;
            memcpy(&v, src + size_t(m) * 4, 4);
            dst[m] = __builtin_bswap32(v);
        }
    }
    inline void SwapWordsNeon(uint32_t* dst, const uint8_t* src, uint32_t count)
    {
        uint32_t m = 0;
#if defined(__aarch64__)
        for (; m + 8 <= count; m += 8)
        {
            vst1q_u8(reinterpret_cast<uint8_t*>(dst + m), vrev32q_u8(vld1q_u8(src + size_t(m) * 4)));
            vst1q_u8(reinterpret_cast<uint8_t*>(dst + m + 4), vrev32q_u8(vld1q_u8(src + size_t(m) * 4 + 16)));
        }
        for (; m + 4 <= count; m += 4)
            vst1q_u8(reinterpret_cast<uint8_t*>(dst + m), vrev32q_u8(vld1q_u8(src + size_t(m) * 4)));
#endif
        SwapWordsRef(dst + m, src + size_t(m) * 4, count - m);
    }

    inline constexpr Switch kConstReuseDefault{ 0, false };
    inline const Switch& ConstReuse()
    {
        static const Switch s = gpu::tiler::SwitchFromEnv("NFSMW_CP_CONST_REUSE", kConstReuseDefault);
        return s;
    }
    inline uint64_t g_constReused = 0, g_constCompared = 0;  // uploads NFSMW_CP_CONST_REUSE made unneeded, and its compares

    inline constexpr Switch kStaticVerticesDefault{ 0, false };
    inline const Switch& StaticVertices()
    {
        static const Switch s = gpu::tiler::SwitchFromEnv("NFSMW_CP_STATIC_VERTICES", kStaticVerticesDefault);
        return s;
    }
    inline bool StaticVerticesVerify()
    {
        static const bool on = [] { const char* v = std::getenv("NFSMW_CP_STATIC_VERTICES_VERIFY"); return v && v[0] == '1'; }();
        return on;
    }

    // NFSMW_CP_STATIC_VERTICES: what is known of each small range (by range;
    // a slot holds one, a range that loses its slot is learnt again).
    struct StaticEntry
    {
        uint32_t base = 0, size = 0;
        uint64_t since = 0;  // the write watch's sequence when its pages were first synced
        uint8_t state = 0;   // kWatching, kStatic, kDynamic
    };
    inline constexpr uint8_t kWatching = 1, kStatic = 2, kDynamic = 3;
    struct StaticTable
    {
        static constexpr uint32_t kSize = 32768;  // 768 KB: a race has a few thousand small ranges, and a lost slot costs a sync
        StaticEntry entries[kSize];
        uint64_t guarded = 0, guardedBytes = 0, learnt = 0, turnedDynamic = 0, verified = 0, differed = 0;
        static uint32_t Slot(uint32_t base, uint32_t size) { return uint32_t(((uint64_t(base) << 32 | size) * 0x9E3779B97F4A7C15ull) >> 49); }
        StaticEntry& At(uint32_t base, uint32_t size) { return entries[Slot(base, size)]; }
    };
    inline StaticTable g_static;

    inline constexpr Switch kIndexBaseDefault{ 1, false };
    inline const Switch& IndexBase()
    {
        static const Switch s = gpu::tiler::SwitchFromEnv("NFSMW_CP_INDEX_BASE", kIndexBaseDefault);
        return s;
    }
    // NFSMW_CP_INDEX_BASE: the index buffer bound in the command buffer
    // (renderer.cpp's state epoch, which a new command buffer and compute work
    // move on) and its index type.
    struct IndexBinding
    {
        uint64_t epoch = 0;
        int type = -1;
    };
    inline IndexBinding g_indexBinding;
    // The draw's firstIndex for indices at `offset` bytes into the bound buffer.
    constexpr uint32_t FirstIndex(uint64_t offset, bool indices16) { return uint32_t(offset / (indices16 ? 2u : 4u)); }

    inline constexpr Switch kNarrowCopiesDefault{ 1, false };
    inline const Switch& NarrowCopies()
    {
        static const Switch s = gpu::tiler::SwitchFromEnv("NFSMW_CP_NARROW_COPIES", kNarrowCopiesDefault);
        return s;
    }
    inline uint64_t g_narrowedCopies = 0, g_narrowedBytes = 0;  // copies narrowed, and the bytes they no longer copy
    // The smallest range it narrows: the draw's indices are scanned once for
    // the first one, and below this the bytes saved don't pay for the scan
    // (c7_CA_NARROW1: 69 copies a frame narrowed, 3.6 MB not copied, the scan
    // of every draw's indices cost what the copies saved).
    inline constexpr uint32_t kNarrowCopyMin = 16 * 1024;

    // The lowest and highest of n 16-bit indices as the GPU reads them (each
    // byte-swapped when `swap`: 8in16 and 8in32), n > 0.
    inline void MinMaxU16(const uint16_t* p, uint32_t n, bool swap, uint32_t& lo, uint32_t& hi)
    {
        uint32_t i = 0;
        uint16_t l = 0xFFFF, h = 0;
#if defined(__aarch64__)
        if (n >= 8)
        {
            uint16x8_t vl = vdupq_n_u16(0xFFFF), vh = vdupq_n_u16(0);
            for (; i + 8 <= n; i += 8)
            {
                uint16x8_t v = vld1q_u16(p + i);
                if (swap)
                    v = vreinterpretq_u16_u8(vrev16q_u8(vreinterpretq_u8_u16(v)));
                vl = vminq_u16(vl, v);
                vh = vmaxq_u16(vh, v);
            }
            l = vminvq_u16(vl);
            h = vmaxvq_u16(vh);
        }
#endif
        for (; i < n; i++)
        {
            const uint16_t v = swap ? __builtin_bswap16(p[i]) : p[i];
            l = std::min(l, v);
            h = std::max(h, v);
        }
        lo = l;
        hi = h;
    }

    inline constexpr Switch kCopyReuseDefault{ 0, false };
    inline const Switch& CopyReuse()
    {
        static const Switch s = gpu::tiler::SwitchFromEnv("NFSMW_CP_COPY_REUSE", kCopyReuseDefault);
        return s;
    }
    inline bool CopyReuseVerify()
    {
        static const bool on = [] { const char* v = std::getenv("NFSMW_CP_COPY_REUSE_VERIFY"); return v && v[0] == '1'; }();
        return on;
    }

    // ---------------------------------------------------------------------
    // NFSMW_CP_COPY_REUSE: the command processor's releases (every point after
    // which the guest may write memory an earlier draw read), counted.
    inline uint64_t g_release = 1;
    inline void Release() { g_release++; }

    // The snapshots of the submission being recorded: a direct-mapped table
    // by range (command processor thread only).
    struct CopyEntry
    {
        uint32_t base = 0, size = 0;
        uint64_t submission = 0, release = 0, offset = 0;
    };
    struct CopyTable
    {
        static constexpr uint32_t kSize = 1024;
        CopyEntry entries[kSize];
        uint64_t reused = 0, reusedBytes = 0, verified = 0, differed = 0, retried = 0;
        static uint32_t Slot(uint32_t base, uint32_t size) { return ((base >> 4) ^ (base >> 14) ^ (size * 0x9E3779B1u >> 7)) & (kSize - 1); }
        // The ring offset of the same range's copy in this submission with no
        // release since, or ~0.
        uint64_t Find(uint32_t base, uint32_t size, uint64_t submission) const
        {
            const CopyEntry& e = entries[Slot(base, size)];
            return e.base == base && e.size == size && e.submission == submission && e.release == g_release ? e.offset : ~uint64_t(0);
        }
        void Note(uint32_t base, uint32_t size, uint64_t submission, uint64_t offset)
        {
            entries[Slot(base, size)] = { base, size, submission, g_release, offset };
        }
    };
    inline CopyTable g_copies;

    // ---------------------------------------------------------------------
    // Indices.

    // Any of the n 16-bit values equal to v.
    inline bool HasU16(const uint16_t* p, uint32_t n, uint16_t v)
    {
        uint32_t i = 0;
#if defined(__aarch64__)
        const uint16x8_t key = vdupq_n_u16(v);
        for (; i + 32 <= n; i += 32)
        {
            const uint16x8_t a = vceqq_u16(vld1q_u16(p + i), key), b = vceqq_u16(vld1q_u16(p + i + 8), key);
            const uint16x8_t c = vceqq_u16(vld1q_u16(p + i + 16), key), d = vceqq_u16(vld1q_u16(p + i + 24), key);
            if (vmaxvq_u16(vorrq_u16(vorrq_u16(a, b), vorrq_u16(c, d))))
                return true;
        }
        for (; i + 8 <= n; i += 8)
            if (vmaxvq_u16(vceqq_u16(vld1q_u16(p + i), key)))
                return true;
#endif
        for (; i < n; i++)
            if (p[i] == v)
                return true;
        return false;
    }

    // The guest's 32-bit word in the order an endian mode gives (renderer.cpp's
    // GpuSwap): 0 none, 1 8in16, 2 8in32, 3 16in32.
    inline uint32_t Swap32(uint32_t w, uint32_t endian)
    {
        switch (endian & 3)
        {
        case 1: return ((w & 0x00FF00FFu) << 8) | ((w >> 8) & 0x00FF00FFu);
        case 2: return __builtin_bswap32(w);
        case 3: return (w << 16) | (w >> 16);
        default: return w;
        }
    }

    // renderer.cpp's ConvertIndices, one index at a time (the rule): `src`
    // the guest's index bytes (16-bit: 2-byte aligned; 32-bit: 4-byte
    // aligned), into `dst`: 16-bit output (out16) keeps 16-bit indices, else
    // 32-bit with the reset index mapped to ~0 when `restart`. For 16-bit
    // indices, 8in16 and 8in32 swap each index's bytes; none and 16in32 keep
    // them. 32-bit indices are swapped by their mode and keep 24 bits.
    inline void ConvertIndicesRef(uint8_t* dst, const uint8_t* src, bool is32, uint32_t endian, uint32_t count, bool out16, bool restart,
        uint32_t resetIndex)
    {
        if (!is32)
        {
            const bool swap = endian == 1 || endian == 2;
            for (uint32_t i = 0; i < count; i++)
            {
                uint16_t v;
                memcpy(&v, src + size_t(i) * 2, 2);
                if (swap)
                    v = __builtin_bswap16(v);
                if (out16)
                    memcpy(dst + size_t(i) * 2, &v, 2);
                else
                {
                    uint32_t x = v;
                    x = restart && x == resetIndex ? 0xFFFFFFFFu : x;
                    memcpy(dst + size_t(i) * 4, &x, 4);
                }
            }
            return;
        }
        for (uint32_t i = 0; i < count; i++)
        {
            uint32_t w;
            memcpy(&w, src + size_t(i) * 4, 4);
            uint32_t v = Swap32(w, endian) & 0xFFFFFF;
            v = restart && v == resetIndex ? 0xFFFFFFFFu : v;
            memcpy(dst + size_t(i) * 4, &v, 4);
        }
    }

    // The same, with NEON where the machine has it (the tail one at a time).
    inline void ConvertIndicesNeon(uint8_t* dst, const uint8_t* src, bool is32, uint32_t endian, uint32_t count, bool out16, bool restart,
        uint32_t resetIndex)
    {
        uint32_t i = 0;
#if defined(__aarch64__)
        if (!is32)
        {
            const bool swap = endian == 1 || endian == 2;
            if (out16)
            {
                if (!swap)
                {
                    memcpy(dst, src, size_t(count) * 2);
                    return;
                }
                for (; i + 16 <= count; i += 16)
                {
                    vst1q_u8(dst + size_t(i) * 2, vrev16q_u8(vld1q_u8(src + size_t(i) * 2)));
                    vst1q_u8(dst + size_t(i) * 2 + 16, vrev16q_u8(vld1q_u8(src + size_t(i) * 2 + 16)));
                }
            }
            else
            {
                const uint32x4_t reset = vdupq_n_u32(resetIndex), ones = vdupq_n_u32(0xFFFFFFFFu);
                for (; i + 8 <= count; i += 8)
                {
                    uint8x16_t b = vld1q_u8(src + size_t(i) * 2);
                    if (swap)
                        b = vrev16q_u8(b);
                    const uint16x8_t h = vreinterpretq_u16_u8(b);
                    uint32x4_t lo = vmovl_u16(vget_low_u16(h)), hi = vmovl_u16(vget_high_u16(h));
                    if (restart)
                    {
                        lo = vbslq_u32(vceqq_u32(lo, reset), ones, lo);
                        hi = vbslq_u32(vceqq_u32(hi, reset), ones, hi);
                    }
                    vst1q_u32(reinterpret_cast<uint32_t*>(dst + size_t(i) * 4), lo);
                    vst1q_u32(reinterpret_cast<uint32_t*>(dst + size_t(i) * 4 + 16), hi);
                }
            }
        }
        else
        {
            const uint32x4_t reset = vdupq_n_u32(resetIndex), ones = vdupq_n_u32(0xFFFFFFFFu), mask = vdupq_n_u32(0xFFFFFFu);
            for (; i + 4 <= count; i += 4)
            {
                uint8x16_t b = vld1q_u8(src + size_t(i) * 4);
                switch (endian & 3)
                {
                case 1: b = vrev16q_u8(b); break;
                case 2: b = vrev32q_u8(b); break;
                case 3: b = vreinterpretq_u8_u16(vrev32q_u16(vreinterpretq_u16_u8(b))); break;
                default: break;
                }
                uint32x4_t v = vandq_u32(vreinterpretq_u32_u8(b), mask);
                if (restart)
                    v = vbslq_u32(vceqq_u32(v, reset), ones, v);
                vst1q_u32(reinterpret_cast<uint32_t*>(dst + size_t(i) * 4), v);
            }
        }
#endif
        if (i < count)
            ConvertIndicesRef(dst + size_t(i) * (out16 && !is32 ? 2 : 4), src + size_t(i) * (is32 ? 4 : 2), is32, endian, count - i, out16, restart,
                resetIndex);
    }

    // ---------------------------------------------------------------------
    // Texture slots: f(d, n) for each set bit n of masks[d], d = 0..2, n
    // lowest first (the order of the 96-slot loop it replaces).
    template<typename F>
    inline void ForEachSlot(const uint32_t (&masks)[3], F&& f)
    {
        for (uint32_t d = 0; d < 3; d++)
            for (uint32_t bits = masks[d]; bits; bits &= bits - 1)
                f(d, uint32_t(__builtin_ctz(bits)));
    }

    // The switches' levels for the frame being recorded, read once a frame
    // (OnFrame, from renderer.cpp's OnSwap) instead of at every use.
    struct Levels
    {
        bool neonIndices = false, textureBits = false, neonRegisters = false, constReuse = false, copyReuse = false, staticVertices = false,
            indexBase = false, narrowCopies = false;
    };
    inline Levels g_on;
    inline void OnFrame(uint64_t frame)
    {
        using gpu::tiler::LevelAt;
        g_on = { LevelAt(NeonIndices(), frame) != 0, LevelAt(TextureBits(), frame) != 0, LevelAt(NeonRegisters(), frame) != 0,
            LevelAt(ConstReuse(), frame) != 0, LevelAt(CopyReuse(), frame) != 0, LevelAt(StaticVertices(), frame) != 0, LevelAt(IndexBase(), frame) != 0,
            LevelAt(NarrowCopies(), frame) != 0 };
    }
}

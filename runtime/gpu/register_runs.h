// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Runs of GPU registers out of a command buffer, the most common thing in
// one: a race's picture writes some 600,000 registers in 47,000 runs, 13 a
// run, nearly all of them a draw's state or the shaders' constants.
//
// From kPlain on a register is only its value. All that WriteRegister does
// more for one is below: fences (the scratch registers), COHER_STATUS_HOST,
// the ring's write pointer, the display's gamma ramp. So are all that the
// games themselves read or write where the CPU sees the registers
// (0x7FC80000 + index * 4): in both games' code that address appears only as
// lis rN,0x7FC8 with a displacement of less than 0x8000, the highest one
// 25,988, which is register 0x1961. These runs therefore skip the copy that
// the CPU would see, and the tests for the special ones.
//
// Header only; tests/register_runs_test.cpp.
#pragma once
#include <cstdint>
#include <cstring>
#if defined(__AVX2__)
#include <immintrin.h>
#endif

namespace gpu::runs
{
    constexpr uint32_t kPlain = 0x2000;

    // A packet of type 0 that writes a run of `count` registers from `base`,
    // not one register again and again, all of them plain.
    inline bool Plain(uint32_t packet, uint32_t base, uint32_t count, uint32_t registers)
    {
        return base >= kPlain && !((packet >> 15) & 1) && base + count <= registers;
    }

    // `count` big-endian words at `from` into `to`. Both may lie
    // anywhere, but not across each other.
    inline void Swap(uint32_t* to, const uint8_t* from, uint32_t count)
    {
#if defined(__AVX2__)
        // Runs are short: whole vectors, then the last one once more from the
        // run's end, over what is there already.
        if (count >= 4)
        {
            const __m128i half = _mm_setr_epi8(3, 2, 1, 0, 7, 6, 5, 4, 11, 10, 9, 8, 15, 14, 13, 12);
            if (count >= 8)
            {
                const __m256i whole = _mm256_broadcastsi128_si256(half);
                const auto eight = [&](uint32_t at) {
                    _mm256_storeu_si256(reinterpret_cast<__m256i*>(to + at),
                        _mm256_shuffle_epi8(_mm256_loadu_si256(reinterpret_cast<const __m256i*>(from + size_t(at) * 4)), whole));
                };
                for (uint32_t at = 0; at + 8 <= count; at += 8)
                    eight(at);
                if (count % 8)
                    eight(count - 8);
                return;
            }
            const auto four = [&](uint32_t at) {
                _mm_storeu_si128(reinterpret_cast<__m128i*>(to + at),
                    _mm_shuffle_epi8(_mm_loadu_si128(reinterpret_cast<const __m128i*>(from + size_t(at) * 4)), half));
            };
            four(0);
            if (count > 4)
                four(count - 4);
            return;
        }
#endif
        for (uint32_t i = 0; i < count; i++)
        {
            uint32_t v;
            memcpy(&v, from + size_t(i) * 4, 4);
            to[i] = __builtin_bswap32(v);
        }
    }
}

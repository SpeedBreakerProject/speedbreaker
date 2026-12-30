// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// A draw's texture slots by the set bits of their masks (tests/cp_tune_test.cpp).
//
// A shader pair names its textures in three masks of 32 fetch constants (2D,
// 3D, cube). A draw reads one to eight of those 96 slots; a loop over all of
// their numbers with a test each is 192 branches a draw (two loops: the
// lookups, and the descriptors' writes), 700,000 a picture in a race.
#pragma once

#include <bit>
#include <cstdint>

namespace gpu::slots
{
    // f(d, n) for each set bit n of masks[d], d = 0..2, n lowest first: the
    // order of the loop over all 96 numbers it stands for.
    template<typename F>
    inline void ForEachSlot(const uint32_t (&masks)[3], F&& f)
    {
        for (uint32_t d = 0; d < 3; d++)
            for (uint32_t bits = masks[d]; bits; bits &= bits - 1)
                f(d, uint32_t(std::countr_zero(bits)));
    }

    // The same by all 96 numbers with a test each (NFSMW_CP_TEXTURE_BITS=0).
    template<typename F>
    inline void ForEachNumber(const uint32_t (&masks)[3], F&& f)
    {
        for (uint32_t d = 0; d < 3; d++)
            for (uint32_t n = 0; n < 32; n++)
                if ((masks[d] >> n) & 1)
                    f(d, n);
    }
}

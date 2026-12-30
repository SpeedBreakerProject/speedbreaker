// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The upload ring bound as the index buffer once per command buffer and index
// type, and each draw's indices found by its firstIndex, instead of the ring
// bound again at the indices' offset for every draw: the same indices read,
// and a race's 3,800 binds a frame fewer. The offsets are whole numbers of
// indices (the ring hands out 256-byte places, the kept lists behind it 64).
//
// NFSMW_CP_INDEX_BASE=0: a bind for every draw. (On Android first, where it
// can also alternate: gpu/cp_tune.h. Header only; tests/cp_tune_test.cpp.)
#pragma once
#include <cstdint>

namespace gpu::indices
{
    // The draw's firstIndex for indices at `offset` bytes into the bound buffer.
    constexpr uint32_t First(uint64_t offset, bool indices16)
    {
        return uint32_t(offset / (indices16 ? 2u : 4u));
    }
}

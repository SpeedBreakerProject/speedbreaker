// The upload ring as the shaders see it. The ring holds one slot per
// submission in flight (renderer.cpp, kSlots), 192 MB in all, 384 MB on
// Android. Most GPUs bind it whole, and a shader gets offsets from its start.
// Some bind less of a storage buffer than that (maxStorageBufferRange: 128 MB
// on the Steam Frame's Adreno and on several phones' GPUs), and a larger range
// breaks Vulkan's rules there, whatever the driver makes of it. Those get the
// one slot the data is in: a descriptor that begins at the slot, and offsets
// from the slot's start. A submission's data never leave its slot there; where
// the ring is bound whole, it may take the next one too (gpu/pass_cut.h,
// TakesNext).
#pragma once
#include <cstdint>

namespace gpu::ring
{
    struct Range
    {
        uint64_t base, size;
        constexpr bool operator==(const Range&) const = default;
    };

    // NFSMW_RING_BY_SLOT=1|0 forces the choice (`env`, null if unset).
    constexpr bool BySlot(const char* env, uint64_t maxStorageBufferRange, uint64_t ringSize)
    {
        if (env && (env[0] == '0' || env[0] == '1') && !env[1])
            return env[0] == '1';
        return maxStorageBufferRange < ringSize;
    }

    // What a descriptor binds for data at `offset` in the ring.
    constexpr Range Bound(bool bySlot, uint64_t offset, uint64_t slotSize, uint64_t ringSize)
    {
        return bySlot ? Range{ offset / slotSize * slotSize, slotSize } : Range{ 0, ringSize };
    }

    // Where the shader finds that data in what is bound.
    constexpr uint64_t InBound(bool bySlot, uint64_t offset, uint64_t slotSize)
    {
        return bySlot ? offset % slotSize : offset;
    }
}

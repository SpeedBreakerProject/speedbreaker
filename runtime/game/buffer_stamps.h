// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Direct3D's stamps on vertex and index buffers, past the write watch.
//
// A Direct3D 9 buffer on the 360 is a small header (its use count, the fence
// of its last use, the address of its data). SetStreamSource (sub_8258D770)
// and SetIndices (sub_8258D868) raise the count of the buffer they put in and
// lower that of the one they take out, with the number of the fence the GPU
// will pass after its last use. The game's meshes come from the disc with these
// headers beside their vertices, in the same pages of memory. So the write
// watch (kernel/write_watch.h) saw the pages of thousands of meshes written in
// every picture, though not a byte of their geometry changed: they faulted
// again after every watch, waited for the GPU where it read guest memory
// itself, and gpu/still_store.h could keep only half of the geometry.
//
// Nothing the GPU reads is in a header. So these two functions run here, as
// the game has them, but store the headers' words through a view of physical
// memory of its own that the watch doesn't protect (Memory::unwatched).
#pragma once
#include <cstdint>

namespace game::buffer_stamps
{
    constexpr uint32_t kUse = 0x80000;         // a header's word 0: one use by the device
    constexpr uint32_t kUsesLeft = 0x00F800FF;  // the uses by the device and by the game: none left, and it's destroyed
    constexpr uint32_t kHeaderFence = 4;
    // Of the device.
    constexpr uint32_t kDirty = 48;            // 64 bits: what to send again
    constexpr uint64_t kDirtyStreams = 0x400;
    constexpr uint32_t kFence = 10396;         // the fence after the commands being written
    constexpr uint32_t kIndexBuffer = 12532;
    constexpr uint32_t kStreams = 12556;       // 8 bytes a stream: the offset, the buffer
    constexpr uint32_t kStrides = 12688;       // a byte a stream: the stride in words

    // `Guest`: Load, Store (32 bits), Load64, Store64, Store8 of guest memory,
    // and Stamp, a header's word. False: nothing was done and the game's own
    // function has to run, because the buffer taken out has no use left (it
    // destroys it: rare, and not worth a copy here).
    template<class Guest>
    bool TakeOut(Guest& g, uint32_t device, uint32_t old, uint32_t next)
    {
        const uint32_t uses = g.Load(old);
        if (old == next)  // out and in again: only the fence is new
        {
            if ((uses & kUsesLeft) == 0)
                return false;
            g.Stamp(old + kHeaderFence, g.Load(device + kFence));
            return true;
        }
        if (((uses - kUse) & kUsesLeft) == 0)
            return false;
        g.Stamp(old + kHeaderFence, g.Load(device + kFence));
        g.Stamp(old, uses - kUse);
        return true;
    }

    // sub_8258D770(device, stream, buffer, offset, stride).
    template<class Guest>
    bool SetStreamSource(Guest& g, uint32_t device, uint32_t stream, uint32_t buffer, uint32_t offset, uint32_t stride)
    {
        const uint32_t slot = device + kStreams + (stream << 3), old = g.Load(slot + 4);
        if (old && !TakeOut(g, device, old, buffer))
            return false;
        if (buffer)
        {
            if (buffer != old)
                g.Stamp(buffer, g.Load(buffer) + kUse);
            g.Store64(device + kDirty, g.Load64(device + kDirty) | kDirtyStreams);
        }
        g.Store(slot + 4, buffer);
        g.Store(slot, offset);
        g.Store8(device + kStrides + stream, uint8_t(stride >> 2));
        return true;
    }

    // sub_8258D868(device, buffer).
    template<class Guest>
    bool SetIndices(Guest& g, uint32_t device, uint32_t buffer)
    {
        const uint32_t old = g.Load(device + kIndexBuffer);
        if (old && !TakeOut(g, device, old, buffer))
            return false;
        if (buffer && buffer != old)
            g.Stamp(buffer, g.Load(buffer) + kUse);
        g.Store(device + kIndexBuffer, buffer);
        return true;
    }
}

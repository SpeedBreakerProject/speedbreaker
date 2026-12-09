// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// PR #93's D3D waits (Simonxdd; cpu/efficiency.h's kD3dSync). D3D's GPU
// busy-waits (debug/d3d_waits.cpp) poll a block of guest memory the GPU
// writes: the fence counter at device + 10384's address and the ring's read
// pointer beside it. With kD3dSync a poll past its first 20 us blocks until
// something may have changed what it polls: a store of the command
// processor's lands in that block (its deferred stores land as the GPU
// completes the work before them, not when it queues them), or the command
// processor publishes the read pointer; at most kBlockTimeout. One count of
// those events: a waiter that sees it moved since its last poll returns at
// once, so the game looks again, and one that blocks is counted in before it
// looks under the mutex, so no event is missed (backoff::GpuWaitPoll's way).
#pragma once
#include <atomic>
#include <chrono>
#include <cstdint>

namespace d3dwaits
{
    // The longest one poll blocks: Simon's 20 ms. A backstop only: every
    // store into the block and every read pointer ends the block, so one that
    // runs out is counted (cpuuse kD3dTimeout) and should not happen.
    inline constexpr auto kBlockTimeout = std::chrono::milliseconds(20);

    // The 256-byte block an address falls in, compared across the CPU's
    // (virtual) and the GPU's (physical) view of the same memory: the high
    // nibble (0x40000000, 0xA0000000, 0xC0000000 ...: how the CPU maps it)
    // masked off, as Simon's change compares them.
    inline constexpr uint32_t Block256(uint32_t address)
    {
        return address & 0x0FFFFF00u;
    }

    // D3D's wait (the game's thread): the address of the block it polls.
    void Watch(uint32_t guestAddress);

    // The command processor's side (any thread): a store at GPU address
    // `address` (`bytes` long) became visible to the game; the read pointer
    // was written back. Both cheap with kD3dSync off and nobody blocked.
    void NoteStore(uint32_t address, uint32_t bytes = 4);
    void NoteReadPointer();

    // A poll past its spin (kD3dSync): returns at once when an event came
    // since this thread's last poll, else blocks for the next one, at most
    // kBlockTimeout. False: it ran out.
    bool Block();
}

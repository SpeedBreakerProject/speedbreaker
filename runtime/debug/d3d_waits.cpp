// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The game's Direct3D GPU waits. sub_825A5B20 is D3D's GPU hang check,
// called once per poll by each of its eight busy-wait loops (fence, ring
// space, idle: 0x82596364, 0x82596908, 0x82597208, 0x82597534, 0x825A995C,
// 0x825AA0E8, 0x825AAF08, 0x825AB234). It is overridden here to back those
// waits off to short sleeps, to park them while the game is suspended, and
// to report, with NFSMW_LOG_D3D_WAIT=1, which counter they poll and how often.
// With cpu/efficiency.h's kD3dSync (PR #93) a poll past its spin blocks until
// the GPU writes what it polls (d3d_waits.h).
#include <stdafx.h>
#include <region/region.h>
#include <kernel/function.h>
#include <cpu/guest_time.h>
#include <cpu/backoff.h>
#include <cpu/efficiency.h>
#include <report/cpu_use.h>
#include <cpu/sync_wait.h>
#include "d3d_waits.h"
#include "timeline.h"

extern "C" PPC_FUNC(__imp__sub_825A5B20);

namespace
{
    // On the 360 a spinning hardware thread cost nothing. Here the game's
    // main thread spun a whole core at 100% while it waited for the command
    // processor, and on the Steam Machine's CPU (two fast cores, four slow
    // ones: see hostcpu::ReserveFastCore) the scheduler kept the spinning
    // thread on a fast core. A wait still spins for its first 20 us, so short
    // waits end on time; after that each poll waits for the command
    // processor's next step, at most 1 ms (item #71; with
    // NFSMW_EFFICIENCY=0 it sleeps 50 us as before: see backoff.h, which
    // also covers macOS's stretched timers). NFSMW_GPU_WAIT_BACKOFF=0 spins
    // throughout. With kD3dSync (PR #93) the poll past the spin blocks until
    // a store lands in the block D3D polls (d3d_waits.h), at most 20 ms. That
    // ends with an event, not on a timer, so it serves Windows too, where the
    // short sleeps would last 1 ms and more, and these polls spun: 20 million
    // a second on a laptop, a whole core in every menu.
    void BackOff(uint32_t args, uint8_t* base)
    {
        backoff::CountGpuWaitPoll();
        const bool onEvent = efficiency::On(efficiency::kD3dSync) && !backoff::SwitchedOff(backoff::kGpuWait);
        if (!onEvent && !backoff::Enabled(backoff::kGpuWait))
            return;
        using Clock = std::chrono::steady_clock;
        thread_local Clock::time_point lastPoll{}, waitStart{};
        auto now = Clock::now();
        if (now - lastPoll > std::chrono::microseconds(200))
            waitStart = now;  // a new wait (one wait's polls are at most ~60 us apart)
        lastPoll = now;
        if (now - waitStart < std::chrono::microseconds(20))
            return;
        if (onEvent)
        {
            const uint32_t device = PPC_LOAD_U32(args + 0);
            const uint32_t block = PPC_LOAD_U32(device + 10384);
            d3dwaits::Watch(block);
            if (d3dwaits::Block())
                cpuuse::Count(cpuuse::kD3dBlock);
            else
            {
                // A block that ran out: nothing it watches changed in 20 ms.
                // The first few, with what was waited for, to find what else
                // the game polls.
                cpuuse::Count(cpuuse::kD3dTimeout);
                static std::atomic<int> said{ 0 };
                if (said.fetch_add(1, std::memory_order_relaxed) < 8)
                    fprintf(stderr, "[d3dwait] a block ran out (%lld ms): block %08X (fence %08X, read pointer %08X), issued %08X, "
                        "target %08X\n", (long long)d3dwaits::kBlockTimeout.count(), block, PPC_LOAD_U32(block), PPC_LOAD_U32(block + 4),
                        PPC_LOAD_U32(device + 10396), PPC_LOAD_U32(args + 8));
            }
        }
        else
            backoff::GpuWaitPoll(std::chrono::microseconds(50));
        lastPoll = Clock::now();
    }

    // d3d_waits.h's count of what may have changed a D3D wait's block.
    std::atomic<uint32_t> s_watched{ ~0u };  // Block256 of the block polled (~0: none yet)
    syncwait::EventCount s_events;

    // Whether the command processor's side counts at all: kD3dSync on, or a
    // wait still blocked from before it was turned off (NFSMW_EFFICIENCY_AB).
    bool Counting()
    {
        return efficiency::On(efficiency::kD3dSync) || s_events.Waiting();
    }
}

namespace d3dwaits
{
    void Watch(uint32_t guestAddress)
    {
        s_watched.store(Block256(guestAddress), std::memory_order_relaxed);
    }

    void NoteStore(uint32_t address, uint32_t bytes)
    {
        if (!Counting())
            return;
        const uint32_t watched = s_watched.load(std::memory_order_relaxed);
        if (Block256(address) == watched || Block256(address + std::max(bytes, 1u) - 1) == watched)
            s_events.Notify();
    }

    void NoteReadPointer()
    {
        if (Counting())
            s_events.Notify();
    }

    bool Block()
    {
        thread_local uint64_t seen = ~0ull;
        return s_events.WaitFor(seen, kBlockTimeout);
    }
}

SB_HOOK(sub_825A5B20)
{
    // While the game is suspended the GPU work these loops wait for is held
    // back (Metal refuses it), and no guest time passes for the hang check:
    // sleep through it instead of spinning a core.
    guesttime::WaitWhileSuspended();
    if (timeline::g_enabled && !timeline::t_waitTargetMarked)
    {
        timeline::t_waitTargetMarked = true;
        uint32_t device = PPC_LOAD_U32(ctx.r3.u32 + 0);
        timeline::Mark(timeline::GameWaitTarget, PPC_LOAD_U32(device + 10396) - PPC_LOAD_U32(ctx.r3.u32 + 8));
    }
    static const bool log = std::getenv("NFSMW_LOG_D3D_WAIT") != nullptr;
    if (log)
    {
        static uint64_t polls = 0;
        static auto last = std::chrono::steady_clock::now();
        polls++;
        auto now = std::chrono::steady_clock::now();
        if (now - last > std::chrono::seconds(1))
        {
            uint32_t args = ctx.r3.u32;
            uint32_t device = PPC_LOAD_U32(args + 0);
            uint32_t counterPtr = PPC_LOAD_U32(device + 10384);
            fprintf(stderr, "[d3dwait] %llu polls/s | counter at %08X = %08X, issued %08X, target %08X\n",
                (unsigned long long)polls, counterPtr, PPC_LOAD_U32(counterPtr), PPC_LOAD_U32(device + 10396),
                PPC_LOAD_U32(args + 8));
            polls = 0;
            last = now;
        }
    }
    BackOff(ctx.r3.u32, base);
    SB_ORIGINAL(sub_825A5B20)(ctx, base);
}

// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The efficiency changes of item #71 (iPhone heat and power): ways of waiting
// that cost less CPU and fewer wake-ups for the same frames, each with a
// switch so it can be measured against the old way and turned off:
//   - kCpSpin: on iOS, Linux and Android, the command processor
//     polls for new work with yields for 0.5 ms, not 2 ms, after its last
//     work and at the start of a WAIT_REG_MEM before it backs off to 100 us
//     sleeps (macOS has had 0.5 ms since v0.2.2; on Windows nothing
//     changes). NFSMW_CP_IDLE_SPIN_US still sets it outright on any
//     platform.
//   - kGpuWait: D3D's GPU busy-waits (sub_825A5B20's hook) past their 20 us
//     of spin wait for the command processor's next step (a write made
//     visible to the game, or a batch finished; at most 1 ms) instead of
//     sleeping 50 us a poll: one wake-up where there were dozens, and no wait
//     that ends up to 50 us after what it waited for (backoff::GpuWaitPoll).
//     Not on Windows, which has no back-off (cpu/backoff.h).
//   - kSleep0: the game's Sleep(0) polls (KeDelayExecutionThread with no
//     time; the guest thread g2 above all) yield for 0.25 ms, not 1 ms, of
//     back-to-back polls before each poll sleeps 100 us (backoff::ZeroDelay):
//     the 1 ms of yields at the start of each of a few hundred polls a second
//     was the busiest spin left (M1 Pro race: g2 0.24 cores, 250 thousand
//     yields a second).
//   - kLateGuard: the back-off's guard against stretched timers (a 100 us
//     sleep that ends 2 ms or more late makes that thread yield, i.e. spin,
//     for the next second) needs 2 late sleeps of the thread's last 8, not
//     1: App Nap's stretched timers make every sleep late and still start it
//     at once, but a thread preempted once no longer spins for a second (an
//     iPhone 18 Pro Max at nominal, run AB-all-1: 19 such seconds on g2 in
//     7 minutes, 57 million yields).
// PR #93 (Simonxdd): waits that block until what they wait for happens,
// instead of polling for it (each its own switch; on by default on Apple and
// Windows, off on every other machine until measured there):
//   - kCpSync: the command processor's idle loop parks until it is given
//     work: the ring's write pointer moved (the game's ring update,
//     sub_82596A20), a submission was asked for (the write watch), or a
//     submission completed while a recording waits to go out; and at the
//     latest when the recording is due (its age) or after 20 ms. With it, a
//     guest store that waits for the GPU (the write watch's stall) asks for
//     its submission once and blocks until a submission completes, instead
//     of asking at every 20 us poll, which woke the parked command processor
//     each time for work already sent (the iPhone's "park storm").
//   - kD3dSync: D3D's GPU busy-waits past their 20 us of spin block until a
//     store lands in the counter block they poll (the fence and the ring's
//     read pointer: at the GPU's completion, not when the command processor
//     queues it) or the command processor publishes the read pointer; at
//     most 20 ms a poll. With NFSMW_GPU_WAIT_BACKOFF=0 these waits spin
//     throughout: then it does nothing, and the [efficiency] line says so.
//   - kRegMemSync: a WAIT_REG_MEM on memory the game's vblank interrupt
//     writes (seen at a vblank: not met before the interrupt, met after)
//     blocks until the next interrupt has run, the vblank's or the one a
//     finished picture raises, at most 50 ms at a time; every other wait
//     polls as before.
//   - kYieldSync: the game's frame worker and the main thread hand the frame
//     over with Sleep(0) loops on one flag (0x82441BBC, 0x82441E4C): they
//     block until the other side changes it (sub_82441EF0 sets it), at most
//     2 ms at a time.
// On by default where measured (cpu/efficiency_choice.h): all eight on Apple
// (macOS and iOS); PR #93's four on Windows; cpspin and lateguard on a Steam
// Deck, where gpuwait and sleep0 cost frames (#71); cpspin, sleep0 and
// lateguard on the Steam Machine, where gpuwait cost frames and saved no CPU
// (#71); Android by its own row (cpu/efficiency_android.h); elsewhere
// (the Steam Frame, other Linux) each waits as before unless named.
// NFSMW_EFFICIENCY=0 turns them all off (each waits the old way: the "base"
// of the measurements); NFSMW_EFFICIENCY=<names> turns on only those
// ("cpspin,gpuwait,sleep0,lateguard,cpsync,d3dsync,regmemsync,yieldsync",
// "sync" for PR #93's four, on any system); "+<names>" adds them to the
// defaults; unset: the defaults.
// NFSMW_EFFICIENCY_AB=<names> (with
// NFSMW_CPU_LOG) turns those on and off in turn at every [cpu] line, starting
// off, so one run measures them against the old way at the same heat, clocks
// and scene; each [cpu] line names the state it covered.
#pragma once
#include <atomic>
#include <string>

namespace efficiency
{
    enum Change
    {
        kCpSpin,
        kGpuWait,
        kSleep0,
        kLateGuard,
        kCpSync,
        kD3dSync,
        kRegMemSync,
        kYieldSync,
        kChanges
    };

    namespace detail
    {
        extern std::atomic<bool> g_on[kChanges];
        void Init();
    }

    // Any thread, live (NFSMW_EFFICIENCY_AB changes it mid-run).
    inline bool On(Change c)
    {
        detail::Init();
        return detail::g_on[c].load(std::memory_order_relaxed);
    }

    // NFSMW_EFFICIENCY_AB: flips the listed changes; returns what the period
    // before ran with ("efficiency ab off: cpspin gpuwait"), or "" without it.
    std::string AlternateForAb();

    // "cpspin on, gpuwait on": the state now, for the log.
    std::string Describe();
}

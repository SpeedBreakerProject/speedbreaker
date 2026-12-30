// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Which submits may end a pass that the guest is still drawing (GitHub #57).
//
// The renderer ends its command buffer when it chooses to, and some submits
// are made only to keep the GPU fed. One in the middle of a guest pass cuts
// it: the rest begins the next command buffer, the same targets loaded again
// and every piece of state bound again. That is ordinary Vulkan, and no other
// GPU we know minds. An Intel UHD G1 (Ice Lake) under Windows does: in all
// seven device losses its GPU markers caught (two in November, five on
// 2026-12-28 with v0.2.10) it had finished such a cut pass as the last step
// of a submission and never got through the start of the one that went on
// with it. So on an Intel integrated GPU under Windows the guest's passes
// stay whole, until their resolve (on the Xbox 360 every pass ends with one):
//   - the submits that only keep the GPU fed wait for it (Waits);
//   - a guest thread that waits for the GPU (kernel/write_watch.cpp) gets a
//     submit in the middle of a pass only when what it waits for is still
//     being recorded, not when it is on its way already (Answers), as it is
//     almost always: such a thread waits for the last frame's work;
//   - the idle loop's submit waits while the GPU has work, and a little
//     longer once it has none (HeldUntil): the way out of a pass the guest
//     leaves open;
//   - a recording whose upload ring slot is full in the middle of a pass goes
//     on in the next slot (TakesNext), and goes once the pass is over.
// What can't wait (a WAIT_REG_MEM, the present) goes at once, as before.
//   NFSMW_PASS_CUT=1    the submits as everywhere else, as before
//                 =0    the guest's passes stay whole, on any GPU
//                 =alt  in turn, 120 frames each (a [perf] window; for
//                       measurements), whole in the first
//   NFSMW_PASS_HOLD_US  how long an open pass may keep an idle GPU waiting
// The [perf] line says how many passes a frame went on in the next
// submission, and how many of them for a waiting thread, by the idle loop and
// for a full slot. NFSMW_LOG_LATENCY=1 also says how many slots more the
// recordings took.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstring>

namespace gpu::pass_cut
{
    enum class Mode : uint8_t { Cut, Whole, Alt };

    // NFSMW_PASS_CUT's value (null: unset), else the device's default.
    inline Mode ModeFor(const char* v, bool intelIntegratedWindows)
    {
        if (v && !std::strcmp(v, "alt"))
            return Mode::Alt;
        if (v && (v[0] == '0' || v[0] == '1') && !v[1])
            return v[0] == '0' ? Mode::Whole : Mode::Cut;
        return intelIntegratedWindows ? Mode::Whole : Mode::Cut;
    }

    // Whether the guest's passes stay whole in frame `frame`.
    constexpr bool Whole(Mode mode, uint64_t frame)
    {
        return mode == Mode::Whole || (mode == Mode::Alt && (frame / 120) % 2 == 0);
    }

    // Whether the submit for `why` (renderer.cpp's s_submitWhy) waits.
    // passOpen: the guest has drawn since its last resolve (an upload between
    // two of its draws ends our pass, not the guest's). over: the idle loop
    // has held the recording long enough (HeldUntil).
    //   3 SubmitIfIdle, after a ring batch   8 a draw to a starving GPU
    //   9 SubmitIfStarving, after an upload  4 the idle loop's SubmitIfDue
    constexpr bool Waits(bool whole, bool passOpen, int why, bool over = false)
    {
        if (!whole || !passOpen)
            return false;
        return why == 3 || why == 8 || why == 9 || (why == 4 && !over);
    }

    // Whether a waiting guest thread's request is answered with a submit.
    // wanted: the newest submission such a thread needs. recording: the
    // number of the one being recorded.
    constexpr bool Answers(bool whole, bool passOpen, uint64_t wanted, uint64_t recording)
    {
        return !whole || !passOpen || wanted >= recording;
    }

    // Until when the idle loop holds a recording with an open pass. While the
    // GPU has work (busy) it loses nothing by that; kBusyHold only bounds it.
    // Without (since emptySince), `idle` after that or after the recording
    // began, whichever came later.
    constexpr std::chrono::microseconds kBusyHold{ 100'000 };
    template <class Time>
    constexpr Time HeldUntil(Time recordStart, Time emptySince, bool busy, std::chrono::microseconds idle)
    {
        return busy ? recordStart + kBusyHold : std::max(recordStart, emptySince) + idle;
    }

    // Whether a recording whose ring slot (16 MB) is full goes on in the next
    // one instead of being submitted. more: how many it has taken so already.
    // The largest pass of a race took up to 16.4 MB (a UHD 620 at 0.75x; nearly
    // all of it constants), so three more leave room for one of three times
    // that. bySlot: the shaders see a single slot of the ring
    // (gpu/ring_slots.h), so what a draw reads can't lie in two.
    constexpr uint32_t kMoreSlots = 3;
    constexpr bool TakesNext(bool whole, bool passOpen, bool bySlot, uint32_t more)
    {
        return whole && passOpen && !bySlot && more < kMoreSlots;
    }
}

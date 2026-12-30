// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Which of its two buffers the game's mixer has handed to XAudio, and the
// buffers that were played before it had noted that (see ea_mixer.h;
// apu/audio.cpp waits by it).
#include <stdafx.h>
#include <region/region.h>
#include "ea_mixer.h"
#include <chrono>
#include <format>
#include <kernel/function.h>

extern "C" PPC_FUNC(__imp__sub_825E3C30);
extern "C" PPC_FUNC(__imp__sub_825E4160);
extern "C" PPC_FUNC(__imp__sub_82852FF8);

namespace
{
    using namespace apu::ea_mixer;

    std::atomic<uint32_t> s_mixer{ 0 };  // the guest object, while its thread runs
    Handover s_handover;
    std::atomic<uint32_t> s_freed{ 0 };  // buffers played before they were marked

    bool HandoverOn()
    {
        static const bool on = [] { const char* v = std::getenv("NFSMW_MIXER_HANDOVER"); return !v || v[0] != '0'; }();
        return on;
    }

    // The mixer's thread: frees the buffers played before they were marked.
    bool FreePlayed(uint8_t* base)
    {
        const uint32_t mixer = s_mixer.load(std::memory_order_relaxed);
        if (!mixer)
            return false;
        bool any = false;
        for (uint32_t i = 0; i < 2; i++)
        {
            if (!s_handover.Take(i))
                continue;
            PPC_STORE_U32(mixer + kBuffers + 4 * i, Free);
            any = true;
        }
        if (any)
        {
            static auto logged = std::chrono::steady_clock::time_point{};
            const auto now = std::chrono::steady_clock::now();
            const uint32_t count = ++s_freed;
            if (count == 1 || now - logged >= std::chrono::seconds(10))
            {
                fprintf(stderr, "[audio] the game's mixer was held up as it handed a block over, and the block was played before it "
                    "was marked: freed (%u time%s so far)\n", count, count == 1 ? "" : "s");
                logged = now;
            }
        }
        return any;
    }

    // The mixer's thread, at each pass of XAudio's: a line once it has had
    // nothing to fill for 2 s (the sound has stopped, and the game will freeze
    // as it waits for a sound to end).
    void NoteStuck(uint8_t* base)
    {
        static uint32_t passes = 0;
        const uint32_t mixer = s_mixer.load(std::memory_order_relaxed);
        if (!mixer)
            return;
        const uint32_t mix = PPC_LOAD_U32(mixer + kNextToMix), hand = PPC_LOAD_U32(mixer + kNextToHand);
        if (mix > 1 || PPC_LOAD_U32(mixer + kBuffers + 4 * mix) == Free)
            passes = 0;
        else if (++passes == 2 * 48000 / 256)
            fprintf(stderr, "[audio] the game's mixer has had no free block for 2 s (blocks %u and %u; it fills %u next and hands over %u)\n",
                PPC_LOAD_U32(mixer + kBuffers), PPC_LOAD_U32(mixer + kBuffers + 4), mix, hand);
    }
}

// The mixer thread's loop: r3 = the mixer, until the game ends its sound.
SB_HOOK(sub_825E3C30)
{
    s_handover.Reset();
    s_mixer.store(ctx.r3.u32, std::memory_order_release);
    SB_ORIGINAL(sub_825E3C30)(ctx, base);
    s_mixer.store(0, std::memory_order_release);
}

// XAudio, once the voice has played a buffer (r3: the mixer, and the buffer's
// mark): frees it and wakes the mixer. (One that isn't marked yet: the mixer
// isn't at its wait, where it frees it.)
SB_HOOK(sub_825E4160)
{
    const uint32_t mixer = PPC_LOAD_U32(ctx.r3.u32), mark = PPC_LOAD_U32(ctx.r3.u32 + 4);
    const uint32_t buffer = (mark - mixer - kBuffers) / 4;
    if (buffer < 2 && mixer == s_mixer.load(std::memory_order_acquire) && HandoverOn() &&
        !s_handover.Played(buffer, PPC_LOAD_U32(mark)))
        return;
    SB_ORIGINAL(sub_825E4160)(ctx, base);
}

// The mixer's wait for its event (the loop is its only caller, and doesn't
// look at the answer).
SB_HOOK(sub_82852FF8)
{
    if (FreePlayed(base))
        return;
    SB_ORIGINAL(sub_82852FF8)(ctx, base);
    if (!FreePlayed(base))
        NoteStuck(base);
}

namespace apu::ea_mixer
{
    bool VoiceIsEmpty()
    {
        const uint32_t mixer = s_mixer.load(std::memory_order_acquire);
        if (!mixer)
            return false;
        uint8_t* base = g_memory.base;  // (PPC_LOAD's)
        const uint32_t first = s_handover.Noted(0) ? Free : PPC_LOAD_U32(mixer + kBuffers);
        const uint32_t second = s_handover.Noted(1) ? Free : PPC_LOAD_U32(mixer + kBuffers + 4);
        return VoiceIsEmpty(PPC_LOAD_U8(mixer + kMixing) != 0, first, second);
    }

    std::string Describe()
    {
        const uint32_t mixer = s_mixer.load(std::memory_order_acquire);
        if (!mixer)
            return {};
        uint8_t* base = g_memory.base;  // (PPC_LOAD's)
        auto state = [&](uint32_t i) {
            const uint32_t mark = PPC_LOAD_U32(mixer + kBuffers + 4 * i);
            return std::string(mark == Free ? "free" : mark == Mixed ? "mixed" : mark == Submitted ? "handed over" : "?") +
                (s_handover.Noted(i) ? " (but played)" : "");
        };
        return std::format("The game's mixer: block 1 is {}, block 2 {}; it fills block {} next and hands over block {} next; "
            "{} played before they were marked.\n", state(0), state(1), PPC_LOAD_U32(mixer + kNextToMix) + 1,
            PPC_LOAD_U32(mixer + kNextToHand) + 1, s_freed.load(std::memory_order_relaxed));
    }
}

// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Which of its two buffers the game's mixer has handed to XAudio (see
// ea_mixer.h; apu/audio.cpp waits by it).
#include <stdafx.h>
#include <region/region.h>
#include "ea_mixer.h"
#include <kernel/function.h>

extern "C" PPC_FUNC(__imp__sub_825E3C30);

namespace
{
    std::atomic<uint32_t> s_mixer{ 0 };  // the guest object, while its thread runs
}

// The mixer thread's loop: r3 = the mixer, until the game ends its sound.
SB_HOOK(sub_825E3C30)
{
    s_mixer.store(ctx.r3.u32, std::memory_order_release);
    SB_ORIGINAL(sub_825E3C30)(ctx, base);
    s_mixer.store(0, std::memory_order_release);
}

namespace apu::ea_mixer
{
    bool VoiceIsEmpty()
    {
        const uint32_t mixer = s_mixer.load(std::memory_order_acquire);
        if (!mixer)
            return false;
        uint8_t* base = g_memory.base;  // (PPC_LOAD's)
        const uint32_t first = PPC_LOAD_U32(mixer + kBuffers), second = PPC_LOAD_U32(mixer + kBuffers + 4);
        return VoiceIsEmpty(PPC_LOAD_U8(mixer + kMixing) != 0, first, second);
    }
}

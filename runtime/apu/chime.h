// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Plays the achievement notification's sounds (apu/chime_synth.h) in the
// game's own mix (apu/chime_mix.h): at the Master Volume, on the speakers the
// game uses, none while muted.
#pragma once
#include <cstdint>

namespace apu
{
    enum class Chime
    {
        Open,   // as the notification pops up and opens
        Close,  // as it closes
    };

    // Main thread.
    void PlayAchievementChime(Chime which);

    // The thread that takes the game's frames (apu/audio.cpp): adds what
    // plays to one frame of `samples` samples x `channels` channels,
    // interleaved, front left and right first.
    void AddAchievementChime(float* frame, uint32_t samples, uint32_t channels);
}

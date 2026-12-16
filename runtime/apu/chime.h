// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Plays the achievement notification's sounds (apu/chime_synth.h) on a
// stream of their own, which SDL mixes with the game's: at the Master
// Volume (squared, as the game's sound), none while muted or muted in the
// background. The stream opens on the first sound; a sound starts over any
// still playing.
#pragma once

namespace apu
{
    enum class Chime
    {
        Open,   // as the notification pops up and opens
        Close,  // as it closes
    };

    // Main thread.
    void PlayAchievementChime(Chime which);
}

// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See chime.h.
#include <stdafx.h>
#include "audio.h"
#include "chime.h"
#include "chime_mix.h"
#include "chime_synth.h"

#include <atomic>
#include <thread>

static_assert(uint32_t(apu::chime::kRate) == apu::kSampleRate, "the sounds are made at the mix's rate");

namespace apu
{
    namespace
    {
        ChimeMix s_mix;

        void Start(Chime which)
        {
            // Made once and kept to the end (the mix may still read them).
            static const chime::Sounds& s_sounds = *new chime::Sounds(chime::Synthesize());
            s_mix.Start(uint32_t(which), which == Chime::Open ? s_sounds.open : s_sounds.close);
        }
    }

    void PlayAchievementChime(Chime which)
    {
        // The first time the sounds have to be made (6 ms on an M1 Pro, more
        // on a phone): on a thread of its own, not between two pictures.
        static std::atomic<bool> s_made{ false };
        if (s_made.load(std::memory_order_acquire))
        {
            Start(which);
            return;
        }
        std::thread([which] {
            Start(which);
            s_made.store(true, std::memory_order_release);
        }).detach();
    }

    void AddAchievementChime(float* frame, uint32_t samples, uint32_t channels)
    {
        s_mix.Add(frame, samples, channels);
    }
}

// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See chime.h.
#include <stdafx.h>
#include "chime.h"
#include "chime_synth.h"

#include <user/settings.h>
#include <video/presenter.h>

#include <SDL3/SDL_audio.h>

#include <cstdio>
#include <vector>

namespace apu
{
    void PlayAchievementChime(Chime which)
    {
        static chime::Sounds s_sounds;
        static SDL_AudioStream* s_stream = nullptr;
        static bool s_failed = false;
        if (s_failed)
            return;
        const bool muted = settings::GetBool(settings::Id::Mute)
            || (!video::WindowFocused() && settings::GetBool(settings::Id::MuteInBackground));
        const float volume = float(settings::GetInt(settings::Id::MasterVolume)) / 100.0f;
        if (muted || volume <= 0.0f)
            return;
        if (!s_stream)
        {
            const SDL_AudioSpec spec{ SDL_AUDIO_F32, 2, chime::kRate };
            s_stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
            if (!s_stream)
            {
                fprintf(stderr, "[achievements] no stream for the chime: %s\n", SDL_GetError());
                s_failed = true;
                return;
            }
            s_sounds = chime::Synthesize();
            SDL_ResumeAudioStreamDevice(s_stream);
        }
        SDL_SetAudioStreamGain(s_stream, volume * volume);
        const std::vector<float>& samples = which == Chime::Open ? s_sounds.open : s_sounds.close;
        SDL_ClearAudioStream(s_stream);  // a sound starts over rather than queueing behind
        SDL_PutAudioStreamData(s_stream, samples.data(), int(samples.size() * sizeof(float)));
    }
}

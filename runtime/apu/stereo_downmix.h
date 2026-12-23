// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The game's 5.1 mix played on a stereo output (apu/audio.cpp), header only
// so that tests/stereo_downmix_test.cpp runs it. GitHub issue #15 (Carbon):
// "very, very low sound volume" on a PC.
//
// The game mixes six channels, as on the Xbox 360 (FL FR FC LFE SL SR; the
// centre carries most of a race). The stream is 5.1 and SDL converts it for
// the device. Where SDL opens the device at 2 channels (Windows' shared-mode
// format with stereo speakers or headphones), SDL's own 5.1 -> stereo matrix
// is normalized so that its coefficients add up to 1 (SDL_Convert51ToStereo:
// front 0.2945, centre 0.2082, LFE 0.0909, surrounds 0.2518 + 0.1545 cross):
// the front channels play at -10.6 dB and the centre at -13.6 dB, both 10.6
// dB under macOS's mixdown: about a third of the level. macOS
// gets 5.1 (SDL opens its queue at 6 channels) and Core Audio mixes it down
// itself (its MatrixMixMap: front 1, centre and surrounds 0.7071, LFE left
// out); iOS and SteamOS's PipeWire are given 5.1 too and mix it down
// themselves; a 5.1 or 7.1 device gets the channels as they are.
//
// So where SDL would mix down to stereo (a 1- or 2-channel device), the frame
// is mixed down here instead, as macOS and ITU-R BS.775 do: L = FL + 0.7071 FC
// + 0.7071 SL, R = FR + 0.7071 FC + 0.7071 SR, the LFE left out. Front sound
// plays at the game's own level. Those sums can pass full scale where the
// game's channels are loud together (its own mixer clamps each channel at
// 1.0), so a peak limiter follows: unity below its knee (-3 dBFS; the same
// bits), a soft curve above it that never reaches its ceiling (-0.1 dBFS),
// an instant attack and a 100 ms release. Every other output is untouched:
// 5.1 as before (the same bits, and SDL converts as it did).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace apu
{
    // Where SDL would mix the game's 5.1 down to stereo or mono itself: a 1-
    // or 2-channel device. 0 (not known), 3-5 and 6+ stay 5.1.
    constexpr bool MixDownHere(int deviceChannels)
    {
        return deviceChannels == 1 || deviceChannels == 2;
    }

    inline constexpr float kDownmixCentre = 0.70710678f;    // -3 dB, to each side
    inline constexpr float kDownmixSurround = 0.70710678f;  // -3 dB, to its side

    // `samples` frames of the game's six channels (interleaved floats, FL FR
    // FC LFE SL SR) as interleaved stereo in `out` (2 x samples floats).
    inline void DownmixToStereo(const float* in6, uint32_t samples, float* out2)
    {
        for (uint32_t i = 0; i < samples; i++)
        {
            const float* s = in6 + i * 6;
            const float centre = s[2] * kDownmixCentre;
            out2[i * 2 + 0] = s[0] + centre + s[4] * kDownmixSurround;
            out2[i * 2 + 1] = s[1] + centre + s[5] * kDownmixSurround;
        }
    }

    // A stereo-linked peak limiter. Static curve (the most it lets through
    // for a peak x): x up to kKnee, then kKnee + (kCeiling - kKnee) *
    // tanh((x - kKnee) / (kCeiling - kKnee)), which leaves the knee at slope 1
    // and stays under kCeiling. The gain follows that curve's need at once
    // when it falls (no sample ever goes over) and returns towards it with
    // kReleaseSeconds; it snaps to the need when within kSnap, so once the
    // signal stays under the knee the gain is exactly 1 and the samples pass
    // bit for bit. The gain is kept in double: in float its last steps
    // towards 1 round away to nothing (it stopped 1.4e-4 short).
    class StereoLimiter
    {
    public:
        static constexpr float kKnee = 0.70794578f;     // -3 dBFS
        static constexpr float kCeiling = 0.98855309f;  // -0.1 dBFS
        static constexpr double kReleaseSeconds = 0.1;
        static constexpr double kSnap = 1e-4;

        explicit StereoLimiter(double sampleRate = 48000.0)
            : m_release(std::exp(-1.0 / (kReleaseSeconds * sampleRate)))
        {
        }

        // The curve: what a peak of x (>= 0) comes out as at most.
        static float Curve(float x)
        {
            if (x <= kKnee)
                return x;
            constexpr float span = kCeiling - kKnee;
            return kKnee + span * std::tanh((x - kKnee) / span);
        }

        // `frames` interleaved stereo frames, in place.
        void Process(float* lr, uint32_t frames)
        {
            for (uint32_t i = 0; i < frames; i++)
            {
                float& l = lr[i * 2];
                float& r = lr[i * 2 + 1];
                const float peak = std::max(std::fabs(l), std::fabs(r));
                if (!std::isfinite(peak))
                {
                    // Not a number or infinite (never seen from the game):
                    // silence, and the gain as it was.
                    l = r = 0.0f;
                    continue;
                }
                const double need = peak > kKnee ? double(Curve(peak) / peak) : 1.0;
                if (need < m_gain)
                    m_gain = need;
                else if (m_gain < need)
                {
                    m_gain = need - (need - m_gain) * m_release;
                    if (need - m_gain < kSnap)
                        m_gain = need;
                }
                if (m_gain != 1.0)
                {
                    // float(m_gain) <= need, a float: rounding can't go past it.
                    const float g = float(m_gain);
                    l *= g;
                    r *= g;
                    m_reduced++;
                    m_lowest = std::min(m_lowest, g);
                }
            }
        }

        float Gain() const { return float(m_gain); }
        void Reset() { m_gain = 1.0; }

        // Since the last TakeStats: frames whose gain wasn't 1, and the
        // lowest gain (1 if none).
        struct Stats
        {
            uint64_t reduced;
            float lowest;
        };
        Stats TakeStats()
        {
            Stats s{ m_reduced, m_lowest };
            m_reduced = 0;
            m_lowest = 1.0f;
            return s;
        }

    private:
        double m_release;
        double m_gain = 1.0;
        uint64_t m_reduced = 0;
        float m_lowest = 1.0f;
    };
}

// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Adds the achievement notification's sounds (apu/chime_synth.h) to the
// frames the game's own mix is written out in (apu/audio.cpp), on the front
// left and right: so the Master Volume, Mute, Mute in Background, the
// speaker layouts and the stereo limiter apply to them as to the game, on one
// stream. Header only; tests/achievements_test.cpp runs it.
//
// One thread starts a sound (the main thread), another adds it (the one that
// takes the game's frames). Each sound has a voice of its own: the close
// starting doesn't cut the open's end off, which would click. The same sound
// started again while it plays starts over.
#pragma once
#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <vector>

namespace apu
{
    class ChimeMix
    {
    public:
        static constexpr uint32_t kVoices = 2;

        // Sound `voice` from its first sample: `samples` is interleaved
        // stereo at the frames' rate, and must stay as it is from then on.
        void Start(uint32_t voice, const std::vector<float>& samples)
        {
            m_samples[voice].store(&samples, std::memory_order_relaxed);
            m_start.fetch_or(1u << voice, std::memory_order_release);
        }

        // Adds the next `count` samples of what plays to `frame`, `count`
        // samples of `channels` channels, interleaved, front left and right
        // first. Returns whether anything played.
        bool Add(float* frame, uint32_t count, uint32_t channels)
        {
            if (m_start.load(std::memory_order_relaxed) != 0)
            {
                const uint32_t start = m_start.exchange(0, std::memory_order_acquire);
                for (uint32_t v = 0; v < kVoices; v++)
                    if (start & (1u << v))
                        m_playing[v] = { m_samples[v].load(std::memory_order_relaxed), 0 };
            }
            bool any = false;
            for (Playing& p : m_playing)
            {
                if (!p.samples)
                    continue;
                any = true;
                const size_t total = p.samples->size() / 2;
                for (uint32_t i = 0; i < count && p.at < total; i++, p.at++)
                {
                    frame[size_t(i) * channels] += (*p.samples)[p.at * 2];
                    frame[size_t(i) * channels + 1] += (*p.samples)[p.at * 2 + 1];
                }
                if (p.at >= total)
                    p.samples = nullptr;
            }
            return any;
        }

    private:
        struct Playing
        {
            const std::vector<float>* samples = nullptr;
            size_t at = 0;
        };
        std::array<std::atomic<const std::vector<float>*>, kVoices> m_samples{};
        std::atomic<uint32_t> m_start{ 0 };
        std::array<Playing, kVoices> m_playing{};  // the adding thread's own
    };
}

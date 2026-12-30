// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The achievement notification's sounds, made here rather than kept as
// recordings (header only; tests/achievements_test.cpp). Their own, not the
// console's: in the spirit of the 360's notification (soft, low, at once
// with the picture, a little room around it) without its notes. Two, each
// following a step of ui/achievement_toast.cpp's animation:
//   - Open: a breath and a water drop (its pitch rising as a bubble's) on a
//     warm tone, 0.1 s in as the disc pops; then a soft low exhale and two
//     notes as the capsule opens (0.25 s on).
//   - Close, from the moment the capsule starts closing: a faint breath of
//     air, then a smaller, higher drop as the disc goes (0.5 s on): the
//     first drop answered. About a third as loud.
// High frequencies rolled off; a few early reflections, as in a small room.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

namespace apu::chime
{
    inline constexpr int kRate = 48000;
    inline constexpr float kPeak = 0.32f;  // the open's peak, of full scale, before the Master Volume
    inline constexpr double kOpenSeconds = 1.6, kCloseSeconds = 1.2;
    // From the close sound's start (the capsule starting to close) to its drop (the disc going).
    inline constexpr double kCloseDropAt = 0.50;

    // One pole low-pass with time constant `ms`.
    struct OnePole
    {
        double a, y = 0.0;
        explicit OnePole(double ms) : a(1.0 - std::exp(-1000.0 / (ms * kRate))) {}
        double operator()(double x) { return y += a * (x - y); }
    };

    namespace detail
    {
        constexpr double kPi = 3.14159265358979323846;

        // Deterministic noise (xorshift), darkened and without its rumble.
        struct Air
        {
            uint32_t state;
            OnePole dark{ 0.5 }, rumble{ 5.0 };
            explicit Air(uint32_t seed) : state(seed) {}
            double operator()()
            {
                state ^= state << 13; state ^= state >> 17; state ^= state << 5;
                const double d = dark(double(state) / 2147483648.0 - 1.0);
                return d - rumble(d);
            }
        };

        // A drop: a sine whose pitch rises from f0 toward f1 as a bubble's does.
        struct Drop
        {
            double f0, f1, amp, at, decay, chirp = 35.0, phase = 0.0;
            double operator()(double t)
            {
                if (t < at)
                    return 0.0;
                const double tt = t - at;
                phase += 2.0 * kPi * (f0 + (f1 - f0) * (1.0 - std::exp(-tt * chirp))) / kRate;
                return amp * (1.0 - std::exp(-tt * 500.0)) * std::exp(-tt * decay) * std::sin(phase);
            }
        };

        struct Tone
        {
            double freq, amp, at, decay, attack = 60.0;
            double operator()(double t) const
            {
                if (t < at)
                    return 0.0;
                const double tt = t - at;
                return amp * (1.0 - std::exp(-tt * attack)) * std::exp(-tt * decay) * std::sin(2.0 * kPi * freq * tt);
            }
        };

        // Up over `rise` from `start` (squared), then down at `fall` per second.
        inline double Swell(double t, double start, double rise, double fall)
        {
            const double up = std::clamp((t - start) / rise, 0.0, 1.0);
            return up * up * std::exp(-std::max(t - start - rise, 0.0) * fall);
        }

        // Softened, then a few early reflections (a small room).
        inline std::vector<double> Room(std::vector<double> x)
        {
            OnePole soft(0.12);
            for (double& v : x)
                v = soft(v);
            std::vector<double> dull(x.size());
            OnePole dim(0.4);
            for (size_t i = 0; i < x.size(); i++)
                dull[i] = dim(x[i]);
            std::vector<double> y = x;
            const struct { int ms; double gain; } taps[] = { { 23, 0.28 }, { 37, 0.22 }, { 53, 0.17 }, { 71, 0.12 }, { 97, 0.08 }, { 131, 0.05 } };
            for (const auto& tap : taps)
            {
                const size_t n = size_t(kRate) * size_t(tap.ms) / 1000;
                for (size_t i = n; i < y.size(); i++)
                    y[i] += tap.gain * dull[i - n];
            }
            return y;
        }

        inline std::vector<double> Open()
        {
            const int n = int(kOpenSeconds * kRate);
            std::vector<double> x(n);
            Air air(0x9E3779B9u);
            constexpr double hit = 0.10;  // with the disc's pop
            Drop drop{ 330.0, 640.0, 0.9, hit, 10.0 };
            const Tone body{ 311.13, 0.25, hit, 5.0 };
            const Tone low{ 233.08, 0.22, 0.30, 4.0, 12.0 }, fifth{ 349.23, 0.12, 0.30, 4.5, 12.0 };  // as the capsule opens
            for (int i = 0; i < n; i++)
            {
                const double t = double(i) / kRate;
                const double rise = std::clamp(t / hit, 0.0, 1.0);
                const double breath = rise * rise * std::exp(-std::max(t - hit, 0.0) * 18.0);
                const double a = air();
                x[i] = a * (breath + 0.55 * Swell(t, 0.25, 0.18, 7.0)) + drop(t) + body(t) + low(t) + fifth(t);
            }
            return Room(std::move(x));
        }

        inline std::vector<double> Close()
        {
            const int n = int(kCloseSeconds * kRate);
            std::vector<double> x(n);
            Air air(0x85EBCA6Bu);
            Drop drop{ 440.0, 800.0, 0.45, kCloseDropAt, 14.0 };
            const Tone body{ 466.16, 0.10, kCloseDropAt, 7.0 };
            for (int i = 0; i < n; i++)
            {
                const double t = double(i) / kRate;
                x[i] = 0.25 * air() * Swell(t, 0.0, 0.30, 9.0) + drop(t) + body(t);
            }
            return Room(std::move(x));
        }

        // Interleaved stereo float, the right channel 12 ms behind, a 50 ms fade at the end.
        inline std::vector<float> Stereo(const std::vector<double>& mono, double gain)
        {
            const size_t n = mono.size(), fade = kRate / 20, delay = size_t(kRate) * 12 / 1000;
            std::vector<float> out(n * 2);
            for (size_t i = 0; i < n; i++)
            {
                const double tail = std::min(1.0, double(n - i) / double(fade));
                out[2 * i] = float(mono[i] * gain * tail);
                out[2 * i + 1] = i >= delay ? float(mono[i - delay] * gain * tail) : 0.0f;
            }
            return out;
        }
    }

    struct Sounds
    {
        std::vector<float> open, close;  // interleaved stereo float at kRate
    };

    // Both, scaled alike: the open's peak at kPeak, the close as quiet as made.
    inline Sounds Synthesize()
    {
        const std::vector<double> open = detail::Open(), close = detail::Close();
        double peak = 0.0;
        for (double v : open)
            peak = std::max(peak, std::abs(v));
        const double gain = peak > 0.0 ? kPeak / peak : 0.0;
        return { detail::Stereo(open, gain), detail::Stereo(close, gain) };
    }
}

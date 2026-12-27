// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// stereo_downmix_test: the game's 5.1 mixed down to stereo for a 1- or
// 2-channel device (apu/stereo_downmix.h; GitHub issue #15 in Carbon: "very,
// very low sound volume" on a PC, where SDL's own normalized mixdown played
// the front at -10.6 dB and the centre at -13.6 dB).
//   1. Which devices: 1 and 2 channels mix down here; 0 (not known), 3-5, 6
//      and 8 stay 5.1, as before.
//   2. The matrix, one channel at a time: front 1 to its side, centre 0.7071
//      to both, surround 0.7071 to its side, LFE nowhere (macOS's
//      MatrixMixMap for the same layouts, ITU-R BS.775). Front-only sound
//      comes out bit for bit, and 10.6 dB above SDL's matrix (the bug's model:
//      SDL_Convert51ToStereo's coefficients, which add up to 1).
//   3. The limiter's curve: the identity up to the knee, continuous with
//      slope 1 there, rising, under the ceiling always.
//   4. Unity below the knee: random stereo up to the knee comes out bit for
//      bit, a fresh limiter or one that has released.
//   5. No clipping: random sums of six channels at full scale (the game's
//      mixer clamps each at 1.0), loud sines, square waves, single-sample
//      spikes, up to 8x full scale: never over the ceiling, never 1.0.
//   6. Release: after a loud second, quiet sound comes out bit for bit again
//      within a second (the gain exactly 1); the gain is back within 1% of
//      unity in about half a second.
//   7. Not a number / infinite samples: silence for those, the gain unharmed.
//   8. The game's race as measured (centre RMS 0.20, peaks at 1.0): the
//      level against SDL's mixdown.
// Build by hand: c++ -std=c++20 -O2 -I runtime tests/stereo_downmix_test.cpp -o /tmp/stereo_downmix_test
#include <apu/stereo_downmix.h>

#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <random>
#include <string>
#include <vector>

namespace
{
    int s_failed = 0;

    void Check(bool ok, const std::string& what)
    {
        if (!ok)
        {
            s_failed++;
            fprintf(stderr, "FAIL: %s\n", what.c_str());
        }
    }

    bool SameBits(float a, float b)
    {
        uint32_t x, y;
        std::memcpy(&x, &a, 4);
        std::memcpy(&y, &b, 4);
        return x == y;
    }

    // SDL3's SDL_Convert51ToStereo (3.4.16 source; 3.4.22 measured the same):
    // what a stereo device got up to now.
    void SdlDownmix(const float* in6, uint32_t samples, float* out2)
    {
        for (uint32_t i = 0; i < samples; i++)
        {
            const float* s = in6 + i * 6;
            out2[i * 2 + 0] = s[0] * 0.294545442f + s[2] * 0.208181813f + s[3] * 0.090909094f + s[4] * 0.251818180f + s[5] * 0.154545456f;
            out2[i * 2 + 1] = s[1] * 0.294545442f + s[2] * 0.208181813f + s[3] * 0.090909094f + s[4] * 0.154545456f + s[5] * 0.251818180f;
        }
    }

    double Rms(const std::vector<float>& v)
    {
        double sum = 0;
        for (float x : v)
            sum += double(x) * x;
        return std::sqrt(sum / double(v.size()));
    }

    float Peak(const std::vector<float>& v)
    {
        float p = 0;
        for (float x : v)
            p = std::max(p, std::fabs(x));
        return p;
    }

    // Runs `in` (interleaved stereo) through `lim` in frames of 256, as audio.cpp does.
    std::vector<float> Limit(apu::StereoLimiter& lim, std::vector<float> in)
    {
        const uint32_t frames = uint32_t(in.size() / 2);
        for (uint32_t at = 0; at < frames; at += 256)
            lim.Process(in.data() + at * 2, std::min<uint32_t>(256, frames - at));
        return in;
    }

    void Devices()
    {
        Check(apu::MixDownHere(1) && apu::MixDownHere(2), "1 and 2 channels mix down here");
        for (int c : { 0, 3, 4, 5, 6, 7, 8, -1 })
            Check(!apu::MixDownHere(c), "a " + std::to_string(c) + "-channel device stays 5.1");
    }

    void Matrix()
    {
        const char* names[6] = { "FL", "FR", "FC", "LFE", "SL", "SR" };
        const float wantL[6] = { 1.0f, 0.0f, 0.70710678f, 0.0f, 0.70710678f, 0.0f };
        const float wantR[6] = { 0.0f, 1.0f, 0.70710678f, 0.0f, 0.0f, 0.70710678f };
        for (int c = 0; c < 6; c++)
        {
            float in[6] = {}, out[2];
            in[c] = 0.5f;
            apu::DownmixToStereo(in, 1, out);
            Check(std::fabs(out[0] - 0.5f * wantL[c]) < 1e-7f && std::fabs(out[1] - 0.5f * wantR[c]) < 1e-7f,
                std::string("matrix: ") + names[c] + " -> L " + std::to_string(out[0] / 0.5f) + " R " + std::to_string(out[1] / 0.5f));
        }
        // Front-only sound (music, menus) bit for bit, and SDL's at -10.6 dB.
        std::mt19937 rng(15);
        std::uniform_real_distribution<float> u(-1.0f, 1.0f);
        std::vector<float> in(256 * 6, 0.0f), here(256 * 2), sdl(256 * 2);
        for (int i = 0; i < 256; i++)
        {
            in[i * 6 + 0] = u(rng);
            in[i * 6 + 1] = u(rng);
        }
        apu::DownmixToStereo(in.data(), 256, here.data());
        SdlDownmix(in.data(), 256, sdl.data());
        bool same = true;
        for (int i = 0; i < 256; i++)
            same = same && SameBits(here[i * 2], in[i * 6]) && SameBits(here[i * 2 + 1], in[i * 6 + 1]);
        Check(same, "front-only sound comes out bit for bit");
        const double db = 20.0 * std::log10(Rms(here) / Rms(sdl));
        Check(std::fabs(db - 10.62) < 0.01, "front-only sound 10.62 dB above SDL's mixdown (got " + std::to_string(db) + ")");
        printf("front only: %.2f dB above SDL's mixdown; centre only: %.2f dB\n", db, 20.0 * std::log10(0.70710678 / 0.208181813));
    }

    void Curve()
    {
        using L = apu::StereoLimiter;
        Check(L::Curve(0.0f) == 0.0f && L::Curve(0.5f) == 0.5f && L::Curve(L::kKnee) == L::kKnee, "the curve is the identity up to the knee");
        const float h = 1e-3f;
        const float slope = (L::Curve(L::kKnee + h) - L::Curve(L::kKnee)) / h;
        Check(std::fabs(slope - 1.0f) < 0.01f, "slope 1 just over the knee (" + std::to_string(slope) + ")");
        float last = 0.0f;
        bool rising = true, under = true;
        for (float x = 0.0f; x < 64.0f; x += 0.001f)
        {
            const float y = L::Curve(x);
            rising = rising && y >= last;
            under = under && y <= L::kCeiling && y < 1.0f;
            last = y;
        }
        Check(rising, "the curve never falls");
        Check(under, "the curve stays under the ceiling");
        printf("curve: 1.0 -> %.4f (%.2f dB), 1.5 -> %.4f, 2.0 -> %.4f, 4.0 -> %.4f\n", L::Curve(1.0f),
            20.0 * std::log10(L::Curve(1.0f)), L::Curve(1.5f), L::Curve(2.0f), L::Curve(4.0f));
    }

    void UnityBelowKnee()
    {
        std::mt19937 rng(7);
        std::uniform_real_distribution<float> u(-apu::StereoLimiter::kKnee, apu::StereoLimiter::kKnee);
        std::vector<float> in(48000 * 2);
        for (float& x : in)
            x = u(rng);
        in[100] = apu::StereoLimiter::kKnee;  // the knee itself
        in[101] = -apu::StereoLimiter::kKnee;
        in[102] = -0.0f;
        apu::StereoLimiter fresh;
        const std::vector<float> out = Limit(fresh, in);
        bool same = true;
        for (size_t i = 0; i < in.size(); i++)
            same = same && SameBits(in[i], out[i]);
        Check(same, "under the knee: bit for bit");
        Check(fresh.TakeStats().reduced == 0, "under the knee: no frame reduced");
    }

    void NoClipping()
    {
        // Sums of six channels at full scale, as the game's mixer gives them
        // (each clamped to [-1, 1]), mixed down, from quiet to all at 1.0.
        std::mt19937 rng(91);
        std::uniform_real_distribution<float> u(-1.0f, 1.0f);
        apu::StereoLimiter lim;
        float worst = 0.0f;
        for (int block = 0; block < 2000; block++)
        {
            const float scale = float(block % 20 + 1) / 20.0f;
            float in6[256 * 6], out2[256 * 2];
            for (float& x : in6)
                x = std::clamp(u(rng) * scale * 1.5f, -1.0f, 1.0f);
            if (block % 7 == 0)
                for (int i = 0; i < 256; i++)  // all six at +1.0: L and R = 2.414
                    for (int c = 0; c < 6; c++)
                        in6[i * 6 + c] = 1.0f;
            apu::DownmixToStereo(in6, 256, out2);
            lim.Process(out2, 256);
            for (float x : out2)
                worst = std::max(worst, std::fabs(x));
        }
        // Sines, squares and single-sample spikes, to 8x full scale.
        for (float amp : { 0.9f, 1.0f, 1.2f, 2.0f, 4.0f, 8.0f })
            for (float hz : { 40.0f, 220.0f, 1000.0f, 9000.0f })
            {
                std::vector<float> sine(48000 * 2), square(48000 * 2);
                for (int i = 0; i < 48000; i++)
                {
                    const float s = amp * std::sin(2.0f * 3.14159265f * hz * float(i) / 48000.0f);
                    sine[i * 2] = s;
                    sine[i * 2 + 1] = -0.5f * s;
                    square[i * 2] = square[i * 2 + 1] = s >= 0 ? amp : -amp;
                }
                apu::StereoLimiter a, b;
                worst = std::max({ worst, Peak(Limit(a, sine)), Peak(Limit(b, square)) });
            }
        std::vector<float> spikes(48000 * 2, 0.1f);
        for (int i = 0; i < 48000; i += 4801)
            spikes[i * 2] = (i & 1) ? -8.0f : 8.0f;
        apu::StereoLimiter c;
        worst = std::max(worst, Peak(Limit(c, spikes)));
        Check(worst <= apu::StereoLimiter::kCeiling * (1.0f + 1e-6f) && worst < 1.0f,
            "never over the ceiling (worst " + std::to_string(worst) + ")");
        printf("no clipping: the loudest sample out %.6f (ceiling %.6f)\n", worst, apu::StereoLimiter::kCeiling);
    }

    void Release()
    {
        apu::StereoLimiter lim;
        std::vector<float> loud(48000 * 2);
        for (int i = 0; i < 48000; i++)
            loud[i * 2] = loud[i * 2 + 1] = 2.0f * std::sin(2.0f * 3.14159265f * 100.0f * float(i) / 48000.0f);
        Limit(lim, loud);
        Check(lim.Gain() < 0.6f, "a loud second holds the gain down (" + std::to_string(lim.Gain()) + ")");
        // Then quiet sound: the gain returns, and then the samples pass bit for bit.
        std::mt19937 rng(35);
        std::uniform_real_distribution<float> u(-0.3f, 0.3f);
        std::vector<float> quiet(48000 * 2);
        for (float& x : quiet)
            x = u(rng);
        int within1 = -1, exact = -1;
        for (int at = 0; at < 48000; at += 256)
        {
            std::vector<float> block(quiet.begin() + at * 2, quiet.begin() + std::min(48000, at + 256) * 2);
            const std::vector<float> in = block;
            lim.Process(block.data(), uint32_t(block.size() / 2));
            if (within1 < 0 && lim.Gain() >= 0.99f)
                within1 = at + 256;
            bool same = true;
            for (size_t i = 0; i < in.size(); i++)
                same = same && SameBits(in[i], block[i]);
            if (exact < 0 && same && lim.Gain() == 1.0f)
                exact = at;
            if (exact >= 0 && !same)
                Check(false, "bit for bit again once released, but not at sample " + std::to_string(at));
        }
        Check(within1 > 0 && within1 <= 48000 * 6 / 10, "within 1% of unity in 0.6 s (" + std::to_string(within1 / 48.0) + " ms)");
        Check(exact >= 0 && exact <= 48000, "bit for bit again within a second (" + std::to_string(exact / 48.0) + " ms)");
        printf("release: within 1%% after %.0f ms, bit for bit from %.0f ms\n", within1 / 48.0, exact / 48.0);
    }

    void NotANumber()
    {
        apu::StereoLimiter lim;
        float lr[8] = { 0.5f, -0.5f, std::numeric_limits<float>::quiet_NaN(), 0.2f, std::numeric_limits<float>::infinity(), 0.1f, 0.25f, 0.25f };
        lim.Process(lr, 4);
        Check(lr[0] == 0.5f && lr[1] == -0.5f && lr[2] == 0.0f && lr[3] == 0.0f && lr[4] == 0.0f && lr[5] == 0.0f &&
            lr[6] == 0.25f && lr[7] == 0.25f && lim.Gain() == 1.0f, "a NaN or infinite sample: silence there, the gain unharmed");
    }

    // The levels of the game's race as measured (Carbon's audio:
    // the centre carries most of it, RMS 0.20, front 0.03-0.14, peaks of the
    // centre at 1.0): a stand-in mix with those levels, through SDL's
    // mixdown and through this one.
    void RaceLevels()
    {
        std::mt19937 rng(2006);
        std::normal_distribution<float> n(0.0f, 1.0f);
        const int samples = 48000 * 10;
        std::vector<float> in6(size_t(samples) * 6), here(size_t(samples) * 2), sdl(size_t(samples) * 2);
        for (int i = 0; i < samples; i++)
        {
            const float level[6] = { 0.10f, 0.10f, 0.20f, 0.02f, 0.06f, 0.06f };
            for (int c = 0; c < 6; c++)
                in6[size_t(i) * 6 + c] = std::clamp(n(rng) * level[c], -1.0f, 1.0f);
        }
        apu::DownmixToStereo(in6.data(), uint32_t(samples), here.data());
        SdlDownmix(in6.data(), uint32_t(samples), sdl.data());
        apu::StereoLimiter lim;
        here = Limit(lim, here);
        const double db = 20.0 * std::log10(Rms(here) / Rms(sdl));
        printf("race-like mix: SDL's mixdown %.1f dBFS RMS (peak %.1f), here %.1f dBFS RMS (peak %.1f): %+.1f dB\n",
            20.0 * std::log10(Rms(sdl)), 20.0 * std::log10(Peak(sdl)), 20.0 * std::log10(Rms(here)), 20.0 * std::log10(Peak(here)), db);
        Check(db > 10.0 && db < 11.5, "the race's level about 10.6 dB above SDL's mixdown (" + std::to_string(db) + ")");
        Check(Peak(here) < 1.0f, "and under full scale");
    }
}

int main()
{
    Devices();
    Matrix();
    Curve();
    UnityBelowKnee();
    NoClipping();
    Release();
    NotANumber();
    RaceLevels();
    if (s_failed)
    {
        fprintf(stderr, "stereo_downmix_test: %d FAILED\n", s_failed);
        return 1;
    }
    printf("stereo_downmix_test: all passed\n");
    return 0;
}

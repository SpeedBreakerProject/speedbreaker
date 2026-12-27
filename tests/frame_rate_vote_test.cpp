// SpeedBreaker tests. GPL-3.0-or-later (see COPYING).
//
// The game's frame rate as told to Android's display (video/frame_rate_vote.h):
// NFSMW_FRAME_RATE_VOTE's values; the first frame with a window asks for the
// game's rate (compatibility DEFAULT, only if seamless), the same rate on the
// same window asks nothing, a change of Frame Rate (or Auto's) and a new window
// ask again; off never asks; fixed asks with FIXED_SOURCE; alt asks for the rate
// and for no preference (0) in turn, 10 s each; a refused call isn't repeated
// every frame on that window, but a new rate or a new window is asked again.
// At 60 fps the rate asked is the display's highest whole multiple of 60 up to
// 120 (RateFor60: 60, 90, 120, 144 and 240 Hz panels' mode lists, sizes,
// rates near a multiple), 60 until the modes are known; at Frame Rate 30 and
// Auto's 30 it is 30 whatever the modes; a change of modes asks again.
//
// Build by hand (from the repo root):
//   c++ -std=c++20 -O2 -UNDEBUG -I runtime tests/frame_rate_vote_test.cpp -o build/frame_rate_vote_test
#include <video/frame_rate_vote.h>

#include <cstdio>
#include <initializer_list>
#include <vector>

using video::FrameRateVote;

namespace
{
    int s_failures = 0;

#define CHECK(cond, ...)                                                    \
    do                                                                      \
    {                                                                       \
        if (!(cond))                                                        \
        {                                                                   \
            s_failures++;                                                   \
            fprintf(stderr, "FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
            fprintf(stderr, __VA_ARGS__);                                   \
            fprintf(stderr, "\n");                                          \
        }                                                                   \
    } while (0)

    constexpr int64_t kFrame = 16'666'667;

    // One frame: true with `ask` when it asks; the call "succeeds" unless `ok` is false.
    bool Frame(FrameRateVote& v, uint64_t window, int rate, int64_t now, FrameRateVote::Ask& ask, bool ok = true)
    {
        if (!v.Update(window, rate, now, ask))
            return false;
        v.Asked(ok);
        return true;
    }

    void Parse()
    {
        CHECK(FrameRateVote::Parse(nullptr) == FrameRateVote::kDefault, "unset");
        CHECK(FrameRateVote::Parse("") == FrameRateVote::kDefault, "empty");
        CHECK(FrameRateVote::Parse("0") == FrameRateVote::Mode::Off, "0");
        CHECK(FrameRateVote::Parse("off") == FrameRateVote::Mode::Off, "off");
        CHECK(FrameRateVote::Parse("1") == FrameRateVote::Mode::Game, "1");
        CHECK(FrameRateVote::Parse("on") == FrameRateVote::Mode::Game, "on");
        CHECK(FrameRateVote::Parse("fixed") == FrameRateVote::Mode::Video, "fixed");
        CHECK(FrameRateVote::Parse("alt") == FrameRateVote::Mode::Alt, "alt");
        CHECK(FrameRateVote::Parse("nonsense") == FrameRateVote::kDefault, "unknown values: the default");
        for (auto m : { FrameRateVote::Mode::Off, FrameRateVote::Mode::Game, FrameRateVote::Mode::Video, FrameRateVote::Mode::Alt })
            CHECK(FrameRateVote::Parse(FrameRateVote::Name(m)) == m, "Name(%s) parses back", FrameRateVote::Name(m));
        CHECK(FrameRateVote::Parse("120") == FrameRateVote::Mode::Rate && FrameRateVote::ParseRate("120") == 120.0f, "120: that rate");
        CHECK(FrameRateVote::Parse("10") == FrameRateVote::Mode::Rate && FrameRateVote::ParseRate("240") == 240.0f, "10 and 240: rates");
        CHECK(FrameRateVote::ParseRate("1") == 0.0f && FrameRateVote::ParseRate("9") == 0.0f && FrameRateVote::ParseRate("241") == 0.0f &&
                  FrameRateVote::ParseRate("60x") == 0.0f && FrameRateVote::ParseRate("99999999999") == 0.0f && FrameRateVote::ParseRate("") == 0.0f,
            "rates outside 10-240, or not a number: none");
        CHECK(FrameRateVote::Parse("9") == FrameRateVote::kDefault, "9: unknown, the default");
        CHECK(FrameRateVote(FrameRateVote::Mode::Rate).GetMode() == FrameRateVote::kDefault, "Rate without a rate: the default");
        // The NDK's values (platform/android.cpp static_asserts the first two).
        CHECK(FrameRateVote::kCompatibilityDefault == 0 && FrameRateVote::kCompatibilityFixedSource == 1, "compatibility values");
        CHECK(FrameRateVote::kOnlyIfSeamless == 0, "ANATIVEWINDOW_CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS is 0");
    }

    void Game()
    {
        FrameRateVote v(FrameRateVote::Mode::Game);
        FrameRateVote::Ask ask;
        int64_t t = 5'000'000'000;
        CHECK(!Frame(v, 0, 60, t, ask), "no window yet: nothing asked");
        CHECK(v.AskedHz() < 0, "nothing asked yet");
        CHECK(Frame(v, 1, 60, t += kFrame, ask), "the first frame with a window asks");
        CHECK(ask.hz == 60.0f && ask.compatibility == FrameRateVote::kCompatibilityDefault &&
                  ask.strategy == FrameRateVote::kOnlyIfSeamless, "60, DEFAULT, only if seamless (got %.0f %d %d)", ask.hz,
            ask.compatibility, ask.strategy);
        int asks = 0;
        for (int i = 0; i < 6000; i++)
            asks += Frame(v, 1, 60, t += kFrame, ask);
        CHECK(asks == 0, "the same rate on the same window: no more asks (%d)", asks);
        CHECK(Frame(v, 1, 30, t += kFrame, ask) && ask.hz == 30.0f, "Frame Rate 30 (or Auto's 30): asked at once");
        CHECK(!Frame(v, 1, 30, t += kFrame, ask), "then nothing");
        CHECK(Frame(v, 1, 60, t += kFrame, ask) && ask.hz == 60.0f, "back to 60: asked");
        CHECK(Frame(v, 2, 60, t += kFrame, ask) && ask.hz == 60.0f, "a new window (back from the background): asked again");
        CHECK(!Frame(v, 2, 60, t += kFrame, ask), "then nothing");
        CHECK(v.AskedHz() == 60.0f, "60 asked");
    }

    void Off()
    {
        FrameRateVote v(FrameRateVote::Mode::Off);
        FrameRateVote::Ask ask;
        int asks = 0;
        int64_t t = 0;
        for (int i = 0; i < 2000; i++)
            asks += Frame(v, 1 + i / 500, i % 300 < 150 ? 60 : 30, t += kFrame, ask);
        CHECK(asks == 0, "off: never asked (%d)", asks);
    }

    void Video()
    {
        FrameRateVote v(FrameRateVote::Mode::Video);
        FrameRateVote::Ask ask;
        CHECK(Frame(v, 7, 30, 1, ask) && ask.hz == 30.0f && ask.compatibility == FrameRateVote::kCompatibilityFixedSource,
            "fixed: FIXED_SOURCE (got %.0f %d)", ask.hz, ask.compatibility);
    }

    void Alt()
    {
        FrameRateVote v(FrameRateVote::Mode::Alt);
        FrameRateVote::Ask ask;
        const int64_t start = 3'000'000'000;
        int64_t t = start;
        CHECK(Frame(v, 1, 60, t, ask) && ask.hz == 60.0f && ask.compatibility == FrameRateVote::kCompatibilityDefault,
            "alt: the rate first");
        // 65 s of frames: turns at 10, 20, ..., 60 s.
        int asks = 0, zeros = 0, sixties = 0;
        int64_t lastTurn = start;
        bool spacing = true;
        while ((t += kFrame) < start + 65'000'000'000)
            if (Frame(v, 1, 60, t, ask))
            {
                asks++;
                (ask.hz == 0.0f ? zeros : sixties)++;
                if (t - lastTurn < FrameRateVote::kAltNs - kFrame || t - lastTurn > FrameRateVote::kAltNs + kFrame)
                    spacing = false;
                lastTurn = t;
                const bool odd = ((t - start) / FrameRateVote::kAltNs) % 2 == 1;
                CHECK(odd == (ask.hz == 0.0f), "odd turns ask for no preference (t %.3f s, %.0f)", double(t - start) / 1e9, ask.hz);
            }
        CHECK(asks == 6 && zeros == 3 && sixties == 3, "six turns, three each (%d, %d, %d)", asks, zeros, sixties);
        CHECK(spacing, "a turn every 10 s");
        // A change of rate within a "rate" turn: asked at once; within a "none" turn: nothing (0 still).
        FrameRateVote w(FrameRateVote::Mode::Alt);
        CHECK(Frame(w, 1, 60, 0, ask) && ask.hz == 60.0f, "alt again");
        CHECK(Frame(w, 1, 30, kFrame, ask) && ask.hz == 30.0f, "30 within the rate's turn: asked");
        CHECK(Frame(w, 1, 30, FrameRateVote::kAltNs + kFrame, ask) && ask.hz == 0.0f, "the none turn");
        CHECK(!Frame(w, 1, 60, FrameRateVote::kAltNs + 2 * kFrame, ask), "a change of rate in the none turn asks nothing");
        CHECK(Frame(w, 1, 60, 2 * FrameRateVote::kAltNs + kFrame, ask) && ask.hz == 60.0f, "the rate's turn: the new rate");
    }

    void Rate()
    {
        FrameRateVote v(FrameRateVote::Mode::Rate, 120.0f);
        FrameRateVote::Ask ask;
        int64_t t = 0;
        CHECK(Frame(v, 1, 60, t += kFrame, ask) && ask.hz == 120.0f && ask.compatibility == FrameRateVote::kCompatibilityDefault,
            "120 asked, DEFAULT (got %.0f %d)", ask.hz, ask.compatibility);
        CHECK(!Frame(v, 1, 30, t += kFrame, ask), "the game's rate changing asks nothing");
        CHECK(Frame(v, 2, 30, t += kFrame, ask) && ask.hz == 120.0f, "a new window: 120 again");
    }

    using Modes = std::vector<FrameRateVote::DisplayMode>;
    constexpr FrameRateVote::DisplayMode kQhd{ 1440, 3120, 60.0f };  // the Pixel 7 Pro's panel at 60 Hz

    // A panel's modes at one size (the Pixel 7 Pro's 1440x3120 unless said).
    Modes At(std::initializer_list<float> rates, int width = 1440, int height = 3120)
    {
        Modes modes;
        for (float hz : rates)
            modes.push_back({ width, height, hz });
        return modes;
    }
    Modes operator+(Modes a, const Modes& b)
    {
        a.insert(a.end(), b.begin(), b.end());
        return a;
    }

    void Choice()
    {
        auto rate60 = [](const Modes& modes, FrameRateVote::DisplayMode current = kQhd) {
            return FrameRateVote::RateFor60(modes, current);
        };
        // The highest whole multiple of 60 up to 120, else 60.
        CHECK(rate60(At({ 60 })) == 60.0f, "a 60 Hz panel: 60");
        CHECK(rate60(At({ 60, 90 })) == 60.0f, "a 90 Hz phone (60 and 90): 60 (got %.0f)", rate60(At({ 60, 90 })));
        CHECK(rate60(At({ 90 })) == 60.0f, "90 only: 60, the game's own");
        CHECK(rate60(At({ 60, 120 })) == 120.0f, "a 120 Hz panel (60 and 120, the Pixel 7 Pro): 120");
        CHECK(rate60(At({ 120 })) == 120.0f, "120 only: 120");
        CHECK(rate60(At({ 60, 90, 120 })) == 120.0f, "60, 90 and 120: 120");
        CHECK(rate60(At({ 60, 120, 144 })) == 120.0f, "a 144 Hz panel that offers 120: 120 (got %.0f)", rate60(At({ 60, 120, 144 })));
        CHECK(rate60(At({ 60, 144 })) == 60.0f, "a 144 Hz panel without 120: 60 (144 isn't a multiple of 60)");
        CHECK(rate60(At({ 60, 120, 240 })) == 120.0f, "a 240 Hz panel that offers 120: 120 (capped; got %.0f)", rate60(At({ 60, 120, 240 })));
        CHECK(rate60(At({ 60, 240 })) == 60.0f, "a 240 Hz panel without 120: 60 (240 is above the cap)");
        CHECK(rate60(At({ 60, 180 })) == 60.0f, "180: above the cap");
        CHECK(rate60(At({ 240, 144, 120, 90, 60 })) == 120.0f, "all five, any order: 120");
        CHECK(rate60(At({ 120, 60, 120, 60, 90, 90 })) == 120.0f, "the same rate twice (modes that differ in other ways): 120");
        CHECK(rate60(At({ 24, 30, 48 })) == 60.0f, "only rates below 60: 60");
        CHECK(rate60(At({ 30, 60, 120 })) == 120.0f, "a 30 Hz mode changes nothing");
        CHECK(rate60(At({ 59.94f, 119.88f })) == 120.0f, "59.94 and 119.88 Hz count as 60 and 120");
        CHECK(rate60(At({ 59.999996f, 120.00001f })) == 120.0f, "a float's noise");
        CHECK(rate60(At({ 60, 118 })) == 60.0f, "118 Hz isn't 120 (more than 1 Hz off)");
        CHECK(rate60(At({ 0, -120, 1e9f })) == 60.0f, "nonsense rates: 60");
        CHECK(rate60({}) == 60.0f && rate60({}, {}) == 60.0f, "no modes (couldn't be read): 60");
        // Only the current size's modes (a switch of size is never seamless), unless it has none or is unknown.
        const Modes split = At({ 60, 120 }, 1080, 2340) + At({ 60 });
        CHECK(rate60(split) == 60.0f, "120 only at another size: 60");
        CHECK(rate60(split, { 1080, 2340, 60.0f }) == 120.0f, "at the size that has 120: 120");
        CHECK(rate60(split, {}) == 120.0f, "the current mode unknown: every mode counts");
        CHECK(rate60(split, { 720, 1600, 60.0f }) == 120.0f, "the current size not listed: every mode counts");
        const Modes pixel = At({ 60, 120 }) + At({ 60, 120 }, 1080, 2340);
        CHECK(rate60(pixel, { 1440, 3120, 120.0f }) == 120.0f && rate60(pixel, { 1080, 2340, 60.0f }) == 120.0f,
            "the Pixel 7 Pro's four modes, at either size and either rate now: 120");
        CHECK(rate60(At({ 60, 120, 60 })) == 120.0f, "Android's frame-rate override mode (the app's rate at the same size): no change");
    }

    void GameWithModes()
    {
        FrameRateVote v(FrameRateVote::Mode::Game);
        FrameRateVote::Ask ask;
        int64_t t = 1'000'000'000;
        CHECK(v.Rate60() == 60.0f, "60 until the modes are known");
        CHECK(v.SetDisplayModes(At({ 60, 120 }), kQhd) == 120.0f && v.Rate60() == 120.0f, "a 120 Hz panel: 120 at 60 fps");
        CHECK(Frame(v, 1, 60, t += kFrame, ask) && ask.hz == 120.0f && ask.compatibility == FrameRateVote::kCompatibilityDefault &&
                  ask.strategy == FrameRateVote::kOnlyIfSeamless,
            "Frame Rate 60: 120 asked first (not 60 then 120), DEFAULT, only if seamless (got %.0f %d %d)", ask.hz, ask.compatibility,
            ask.strategy);
        int asks = 0;
        for (int i = 0; i < 6000; i++)
            asks += Frame(v, 1, 60, t += kFrame, ask);
        CHECK(asks == 0, "then nothing (%d)", asks);
        CHECK(Frame(v, 1, 30, t += kFrame, ask) && ask.hz == 30.0f, "Frame Rate 30: 30 (got %.0f)", ask.hz);
        asks = 0;
        for (int i = 0; i < 600; i++)
            asks += Frame(v, 1, 30, t += kFrame, ask);
        CHECK(asks == 0, "then nothing (%d)", asks);
        CHECK(Frame(v, 1, 60, t += kFrame, ask) && ask.hz == 120.0f, "Frame Rate 60 again: 120");
        CHECK(Frame(v, 2, 60, t += kFrame, ask) && ask.hz == 120.0f, "a new window: 120 again");
        CHECK(v.SetDisplayModes(At({ 60, 120 }), { 1440, 3120, 120.0f }) == 120.0f && !Frame(v, 2, 60, t += kFrame, ask),
            "the modes read again, the same (the panel now at 120): nothing asked");
        CHECK(v.SetDisplayModes(At({ 60, 90 }), kQhd) == 60.0f && Frame(v, 2, 60, t += kFrame, ask) && ask.hz == 60.0f,
            "a display change to one without 120: 60 asked at once (got %.0f)", ask.hz);
        CHECK(Frame(v, 2, 30, t += kFrame, ask) && ask.hz == 30.0f, "30");
        CHECK(v.SetDisplayModes(At({ 60, 120 }), kQhd) == 120.0f && !Frame(v, 2, 30, t += kFrame, ask),
            "at 30 fps a change of modes asks nothing (30 stays)");
        CHECK(Frame(v, 2, 60, t += kFrame, ask) && ask.hz == 120.0f, "back at 60: 120");
    }

    void AutoWithModes()
    {
        // Auto: the vote sees video::FrameRate(), Auto's 60 or 30 of the moment.
        FrameRateVote v(FrameRateVote::Mode::Game);
        FrameRateVote::Ask ask;
        v.SetDisplayModes(At({ 60, 120 }), kQhd);
        int64_t t = 0;
        CHECK(Frame(v, 1, 60, t += kFrame, ask) && ask.hz == 120.0f, "Auto at 60: 120");
        CHECK(Frame(v, 1, 30, t += 30'000'000'000, ask) && ask.hz == 30.0f, "Auto drops to 30 (hot): 30 at once");
        CHECK(!Frame(v, 1, 30, t += kFrame, ask), "then nothing");
        CHECK(Frame(v, 1, 60, t += 120'000'000'000, ask) && ask.hz == 120.0f, "Auto's try at 60: 120");
        CHECK(Frame(v, 1, 30, t += 10'000'000'000, ask) && ask.hz == 30.0f, "and back to 30: 30");
        // An Auto that starts at 30 (a hot phone): 30 first.
        FrameRateVote w(FrameRateVote::Mode::Game);
        w.SetDisplayModes(At({ 60, 120 }), kQhd);
        CHECK(Frame(w, 1, 30, kFrame, ask) && ask.hz == 30.0f, "Auto starting at 30: 30 (got %.0f)", ask.hz);
    }

    void OtherPanels()
    {
        struct Panel
        {
            const char* name;
            Modes modes;
            float at60;
        };
        const Panel panels[] = {
            { "60 Hz", At({ 60 }), 60.0f },
            { "90 Hz", At({ 60, 90 }), 60.0f },
            { "120 Hz", At({ 60, 120 }), 120.0f },
            { "144 Hz", At({ 60, 90, 120, 144 }), 120.0f },
            { "240 Hz", At({ 60, 120, 144, 240 }), 120.0f },
            { "unread", {}, 60.0f },
        };
        for (const Panel& p : panels)
        {
            FrameRateVote v(FrameRateVote::Mode::Game);
            FrameRateVote::Ask ask;
            v.SetDisplayModes(p.modes, kQhd);
            CHECK(Frame(v, 1, 60, kFrame, ask) && ask.hz == p.at60, "%s: %.0f at Frame Rate 60 (got %.0f)", p.name, p.at60, ask.hz);
            CHECK(Frame(v, 1, 30, 2 * kFrame, ask) && ask.hz == 30.0f, "%s: 30 at Frame Rate 30 (got %.0f)", p.name, ask.hz);
        }
    }

    void SwitchesWithModes()
    {
        FrameRateVote::Ask ask;
        {
            FrameRateVote v(FrameRateVote::Mode::Off);
            v.SetDisplayModes(At({ 60, 120 }), kQhd);
            CHECK(!Frame(v, 1, 60, kFrame, ask) && !Frame(v, 1, 30, 2 * kFrame, ask), "off: never asked, modes or not");
        }
        {
            FrameRateVote v(FrameRateVote::Mode::Video);
            v.SetDisplayModes(At({ 60, 120 }), kQhd);
            CHECK(Frame(v, 1, 60, kFrame, ask) && ask.hz == 60.0f && ask.compatibility == FrameRateVote::kCompatibilityFixedSource,
                "fixed: the game's own 60, FIXED_SOURCE (got %.0f %d)", ask.hz, ask.compatibility);
            CHECK(Frame(v, 1, 30, 2 * kFrame, ask) && ask.hz == 30.0f, "fixed: 30");
        }
        for (float rate : { 60.0f, 90.0f, 120.0f })
        {
            FrameRateVote v(FrameRateVote::Mode::Rate, rate);
            v.SetDisplayModes(At({ 60, 120 }), kQhd);
            CHECK(Frame(v, 1, 60, kFrame, ask) && ask.hz == rate, "a number (%.0f): that rate, the modes aside (got %.0f)", rate, ask.hz);
            CHECK(!Frame(v, 1, 30, 2 * kFrame, ask), "a number: the game's rate changing asks nothing");
        }
        {
            FrameRateVote v(FrameRateVote::Mode::Alt);
            v.SetDisplayModes(At({ 60, 120 }), kQhd);
            CHECK(Frame(v, 1, 60, 0, ask) && ask.hz == 120.0f, "alt: the default's 120 first");
            CHECK(Frame(v, 1, 60, FrameRateVote::kAltNs + kFrame, ask) && ask.hz == 0.0f, "then no preference");
            CHECK(Frame(v, 1, 60, 2 * FrameRateVote::kAltNs + kFrame, ask) && ask.hz == 120.0f, "then 120");
        }
    }

    void Refused()
    {
        FrameRateVote v(FrameRateVote::Mode::Game);
        FrameRateVote::Ask ask;
        int64_t t = 0;
        CHECK(Frame(v, 1, 60, t += kFrame, ask, false), "asked, refused");
        int asks = 0;
        for (int i = 0; i < 600; i++)
            asks += Frame(v, 1, 60, t += kFrame, ask, false);
        CHECK(asks == 0, "a refused rate isn't asked again every frame on that window (%d)", asks);
        CHECK(Frame(v, 1, 30, t += kFrame, ask) && ask.hz == 30.0f, "a new rate is asked (and taken)");
        CHECK(Frame(v, 1, 60, t += kFrame, ask) && ask.hz == 60.0f, "the refused rate again after a change: asked");
        CHECK(Frame(v, 2, 60, t += kFrame, ask, false), "a new window, refused");
        CHECK(v.AskedHz() < 0, "nothing on the new window");
        CHECK(!Frame(v, 2, 60, t += kFrame, ask), "not again on it");
        CHECK(Frame(v, 3, 60, t += kFrame, ask), "another window: asked");
    }
}

int main()
{
    Parse();
    Game();
    Off();
    Video();
    Alt();
    Rate();
    Choice();
    GameWithModes();
    AutoWithModes();
    OtherPanels();
    SwitchesWithModes();
    Refused();
    if (s_failures)
    {
        fprintf(stderr, "frame_rate_vote_test: %d FAILED\n", s_failures);
        return 1;
    }
    printf("frame_rate_vote_test: all passed\n");
    return 0;
}

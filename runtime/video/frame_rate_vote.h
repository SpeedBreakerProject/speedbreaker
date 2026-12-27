// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Android: the game's frame rate, told to the display. A phone's screen may
// run at several refresh rates (the Pixel 7 Pro: 60 and 120 Hz), and Android
// picks one from what the windows on screen ask for
// (ANativeWindow_setFrameRate). The game's frame clock is its own 60 Hz
// guest vblank (30 Hz at Frame Rate 30, or while Auto is at 30), free-running
// on a phone (no VK_KHR_present_wait there: presenter.cpp). Header only: what
// is asked for and when (tests/frame_rate_vote_test.cpp); the presenter asks
// Android once a frame and reads the display's modes (video/presenter.cpp,
// Android only), platform/android.cpp makes the calls.
//
// What is asked:
//   - at 60 fps (Frame Rate 60, or Auto at 60): the display's highest refresh
//     rate that is a whole multiple of 60, up to 120 (RateFor60): 120 on a
//     panel with a 120 Hz mode (120, 144 or 240 Hz panels that offer it), 60
//     where there is none (a 90 Hz phone). A frame that misses a refresh
//     then waits at most 8.3 ms for the next, not 16.7 ms: on the Pixel 7 Pro
//     at ~42 fps, asking 60 left frames on screen for 1 or 2 refreshes of
//     16.7 ms (SD ~8.2 ms), asking 120 for 2 or 3 of 8.3 ms (SD 3.3-4.1 ms),
//     at the same fps and heat (measured for v0.2.9). The modes are
//     read at the first frame, for each new window and after a display
//     change, never on other frames (SetDisplayModes; 60 until known);
//   - at 30 fps (Frame Rate 30, or Auto at 30): 30, which puts a panel that
//     has it at 30 Hz, every frame shown for one refresh;
//   - a change of the setting or an Auto switch is asked for on the next
//     frame;
//   - compatibility DEFAULT ("game content": Android may choose a refresh rate
//     the window then simply runs at), not FIXED_SOURCE (video: Android
//     prefers a rate the content divides, and a touch may raise the refresh
//     for a while);
//   - the change only if seamless (ANativeWindow_setFrameRate's own default;
//     a switch that would blank the screen is not wanted for a game).
// Asked again for each new native window (Android gives the app a new one
// after the background), after each change of rate and when the display's
// modes give another rate for 60; nothing else.
//
// NFSMW_FRAME_RATE_VOTE: 0 never asks and reads no modes (as before), 1 the
// above (the default), fixed the game's own rate (60 or 30) with
// FIXED_SOURCE (to compare), alt the above and "no preference" (0 fps: the
// system's own choice, as when never asked) in turn, kAltNs each, for
// comparisons within one run (each turn is logged with its time on the steady
// clock, Android's CLOCK_MONOTONIC, the compositor's clock too), and a number
// from 10 to 240 that rate whatever the game's (to compare: 60 asks for 60
// always).
#pragma once
#include <cmath>
#include <cstdint>
#include <span>
#include <string_view>

namespace video
{
    class FrameRateVote
    {
    public:
        enum class Mode
        {
            Off,    // never asked: the system chooses (before this)
            Game,   // 30 at 30 fps, RateFor60 at 60; compatibility DEFAULT
            Video,  // the game's own rate (60 or 30), compatibility FIXED_SOURCE (comparisons)
            Alt,    // Game and "no preference" in turn, kAltNs each (comparisons)
            Rate,   // a given rate, whatever the game's (comparisons)
        };
        // Without NFSMW_FRAME_RATE_VOTE.
        static constexpr Mode kDefault = Mode::Game;
        static constexpr int64_t kAltNs = 10'000'000'000;  // 10 s

        // <android/native_window.h>'s values (platform/android.cpp checks
        // they are the NDK's).
        static constexpr int8_t kCompatibilityDefault = 0;      // ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT
        static constexpr int8_t kCompatibilityFixedSource = 1;  // ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_FIXED_SOURCE
        static constexpr int8_t kOnlyIfSeamless = 0;            // ANATIVEWINDOW_CHANGE_FRAME_RATE_ONLY_IF_SEAMLESS

        // The most asked for at 60 fps, and how far a mode's refresh rate may
        // be from a whole multiple of 60 and still count as one (119.88 or
        // 60.0001 Hz: 120 and 60).
        static constexpr float kTopRateHz = 120.0f;
        static constexpr float kMultipleToleranceHz = 1.0f;

        // A display mode (Android's Display.Mode): its size in pixels and its
        // refresh rate. 0x0: unknown.
        struct DisplayMode
        {
            int width = 0;
            int height = 0;
            float hz = 0.0f;
        };

        // The rate asked for at 60 fps: the highest refresh rate among the
        // display's `modes` that is a whole multiple of 60, up to kTopRateHz
        // (120 on 120, 144 and 240 Hz panels that offer 120); 60, the game's
        // own, when none is (no modes known, or none of their rates is a
        // multiple of 60 up to 120). Only the modes of `current`'s size count
        // (a switch to another size is never seamless), unless `current` is
        // unknown (0x0) or no mode has its size.
        static float RateFor60(std::span<const DisplayMode> modes, DisplayMode current)
        {
            bool sized = false;
            for (const DisplayMode& m : modes)
                sized |= current.width > 0 && m.width == current.width && m.height == current.height;
            float best = 0.0f;
            for (const DisplayMode& m : modes)
            {
                if (sized && (m.width != current.width || m.height != current.height))
                    continue;
                const float multiple = 60.0f * std::round(m.hz / 60.0f);
                if (multiple >= 60.0f && multiple <= kTopRateHz && std::fabs(m.hz - multiple) <= kMultipleToleranceHz && multiple > best)
                    best = multiple;
            }
            return best > 0.0f ? best : 60.0f;
        }

        struct Ask
        {
            float hz = 0;  // 0: no preference (the system's choice)
            int8_t compatibility = kCompatibilityDefault;
            int8_t strategy = kOnlyIfSeamless;
        };

        // NFSMW_FRAME_RATE_VOTE's value (nullptr: unset).
        static Mode Parse(const char* value)
        {
            if (!value || !*value)
                return kDefault;
            const std::string_view v(value);
            if (v == "0" || v == "off")
                return Mode::Off;
            if (v == "1" || v == "on" || v == "game")
                return Mode::Game;
            if (v == "fixed" || v == "video")
                return Mode::Video;
            if (v == "alt")
                return Mode::Alt;
            if (ParseRate(value) > 0)
                return Mode::Rate;
            return kDefault;
        }

        // A number from 10 to 240 in NFSMW_FRAME_RATE_VOTE: that rate (Mode::Rate); else 0.
        static float ParseRate(const char* value)
        {
            if (!value || !*value)
                return 0.0f;
            int n = 0;
            for (const char* c = value; *c; c++)
            {
                if (*c < '0' || *c > '9' || n > 1000)
                    return 0.0f;
                n = n * 10 + (*c - '0');
            }
            return n >= 10 && n <= 240 ? float(n) : 0.0f;
        }

        static const char* Name(Mode mode)
        {
            switch (mode)
            {
            case Mode::Off:
                return "off";
            case Mode::Game:
                return "on";
            case Mode::Video:
                return "fixed";
            case Mode::Alt:
                return "alt";
            case Mode::Rate:
                return "rate";
            }
            return "?";
        }

        // `rateHz`: Mode::Rate's rate (ParseRate).
        explicit FrameRateVote(Mode mode, float rateHz = 0.0f) : m_mode(mode), m_rateHz(rateHz)
        {
            if (m_mode == Mode::Rate && m_rateHz <= 0.0f)
                m_mode = kDefault;
        }

        Mode GetMode() const { return m_mode; }
        float RateHz() const { return m_rateHz; }

        // The display's modes, read at the first frame, for each new window
        // and after a display change: the rate asked for at 60 fps from now
        // on (RateFor60; asked on the next Update if it differs), returned.
        float SetDisplayModes(std::span<const DisplayMode> modes, DisplayMode current)
        {
            m_rate60 = RateFor60(modes, current);
            return m_rate60;
        }
        // The rate asked for at 60 fps (60 until the modes are known).
        float Rate60() const { return m_rate60; }

        // Once a frame, with a window to ask on: `window` changes with each
        // new native window (any value but 0), `rate` is the game's frame
        // rate (60 or 30; 60 asks for Rate60()), `nowNs` the steady clock.
        // True with `ask` filled when Android is to be asked now; then
        // Asked() with the result.
        bool Update(uint64_t window, int rate, int64_t nowNs, Ask& ask)
        {
            if (m_mode == Mode::Off || window == 0)
                return false;
            if (!m_started)
            {
                m_started = true;
                m_start = nowNs;
            }
            float hz = m_mode == Mode::Rate ? m_rateHz : m_mode == Mode::Video || rate != 60 ? float(rate) : m_rate60;
            if (m_mode == Mode::Alt && ((nowNs - m_start) / kAltNs) % 2 == 1)
                hz = 0.0f;
            if (window == m_window && hz == m_hz)
                return false;
            if (window == m_window && hz == m_failedHz)
                return false;  // refused once already for this window: not again every frame
            ask.hz = hz;
            ask.compatibility = m_mode == Mode::Video ? kCompatibilityFixedSource : kCompatibilityDefault;
            ask.strategy = kOnlyIfSeamless;
            m_pendingWindow = window;
            m_pendingHz = hz;
            return true;
        }

        // The call's result for the last Update that returned true: on
        // success that rate is what this window has; on failure it is not
        // asked for again on this window (until the rate changes).
        void Asked(bool ok)
        {
            if (ok)
            {
                m_window = m_pendingWindow;
                m_hz = m_pendingHz;
                m_failedHz = -1.0f;
            }
            else
            {
                if (m_pendingWindow != m_window)
                {
                    m_window = m_pendingWindow;
                    m_hz = -1.0f;  // nothing asked on this window yet
                }
                m_failedHz = m_pendingHz;
            }
        }

        // The rate this window was last asked for (-1: none yet).
        float AskedHz() const { return m_hz; }

    private:
        Mode m_mode;
        float m_rateHz;
        float m_rate60 = 60.0f;
        bool m_started = false;
        int64_t m_start = 0;
        uint64_t m_window = 0;
        float m_hz = -1.0f;
        float m_failedHz = -1.0f;
        uint64_t m_pendingWindow = 0;
        float m_pendingHz = -1.0f;
    };
}

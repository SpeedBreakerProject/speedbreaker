// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The one-time hint that says how to open SpeedBreaker's settings: nothing
// in the game says so otherwise. When it shows and what it says on each
// platform; the presenter feeds it (video/presenter.cpp), ui::ShowNotice
// draws it. Header only: tests/menu_hint_test.cpp checks it.
//
// Shown when, all at once:
//   - not closed before and the settings never opened (settings.toml's [app]
//     menu_hint: closing the hint records it, and so does opening the
//     settings any way at all, ui.cpp's OpenSettings, so a player who found
//     them never sees it);
//   - not a scripted run (a test's NFSMW_INPUT_SCRIPT, NFSMW_UI_KEYS, a
//     virtual pad...: the game would pause under the script);
//   - a calm moment, as for the refresh-rate notice (video/refresh_notice.h):
//     the game has shown frames for kSessionSec (past the logos and the
//     intro), they have come without a gap for kFlowingSec (not a load), no
//     movie has played for kMovieQuietSec, the controls have been idle for
//     kIdleSec (a menu or the title screen; not a race, whose throttle is
//     held), and no other panel or the settings menu is open (the installer,
//     What's new, the refresh-rate notice).
// NFSMW_MENU_HINT=0 never shows it; =1 shows it on every launch, recorded or
// not, scripted or not (tests).
// While it shows the game pauses, as for the other notices; A, B, Start, Esc
// or OK closes it, and so does opening the settings, which works over it (a
// player does at once what it says). It is recorded then.
//
// The words follow what ui.cpp accepts on each platform: F1 everywhere there
// is a keyboard, Cmd+, on a Mac too, Back + Start together on any controller
// (View + Menu on newer Xbox pads and the Steam Deck), and a three-finger tap
// on a touchscreen.
#pragma once
#include <cstdio>
#include <cstdlib>
#include <string>

#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif

namespace ui
{
    struct MenuHint
    {
        enum class Platform
        {
            Windows,
            Mac,
            LinuxDesktop,  // a Linux desktop, or SteamOS's Desktop Mode, but not on a Steam Deck
            GameMode,      // SteamOS Game Mode, not on a Steam Deck (a Steam Machine)
            SteamDeck,     // either mode
            SteamFrame,    // arm64 Linux
            IPhoneIPad,
            Android,
        };

        struct Inputs
        {
            bool recorded = false;          // settings.toml's [app] menu_hint
            const char* scriptedBy = nullptr;  // the variable that gives a scripted run away, or nullptr
            int forced = -1;                // NFSMW_MENU_HINT: -1 unset, 0 never, 1 always
            double sessionSec = 0;          // since the first game frame
            double flowingSec = 0;          // since the last gap of kGapMs between game frames
            double movieQuietSec = 1e9;     // since the last movie frame
            double idleSec = 0;             // since the controls were last used
            bool uiBusy = false;            // a panel or the settings menu is open
        };
        enum class Verdict
        {
            Never,  // not this run (reason)
            Wait,   // maybe later (reason)
            Show,
        };
        struct Decision
        {
            Verdict verdict = Verdict::Never;
            const char* reason = "";
        };

        // The refresh-rate notice's calm moment (video/refresh_notice.h).
        static constexpr double kSessionSec = 30.0;
        static constexpr double kFlowingSec = 5.0;
        static constexpr double kGapMs = 250.0;
        static constexpr double kIdleSec = 3.0;
        static constexpr double kMovieQuietSec = 2.0;

        // NFSMW_MENU_HINT's value: 0, 1, or -1 (unset or anything else).
        static int Forced(const char* value)
        {
            return value && (value[0] == '0' || value[0] == '1') && value[1] == 0 ? value[0] - '0' : -1;
        }

        // A scripted run: the variable that gives it away (set and not
        // empty), or nullptr. The update check's list (update/updater.cpp).
        static const char* ScriptedBy()
        {
            for (const char* name : { "NFSMW_VIRTUAL_PAD", "NFSMW_UI_KEYS", "NFSMW_INPUT_SCRIPT", "NFSMW_CHECK_PRESENT_SEC",
                     "NFSMW_TEST_NO_BROWSER" })
                if (const char* v = std::getenv(name); v && *v)
                    return name;
            return nullptr;
        }

        static Decision Decide(const Inputs& in)
        {
            if (in.forced == 0)
                return { Verdict::Never, "NFSMW_MENU_HINT=0" };
            if (in.forced != 1)
            {
                if (in.recorded)
                    return { Verdict::Never, "closed before, or the settings were opened (settings.toml [app] menu_hint)" };
                if (in.scriptedBy)
                    return { Verdict::Never, "a scripted run" };
            }
            if (in.sessionSec < kSessionSec)
                return { Verdict::Wait, "starting up" };
            if (in.flowingSec < kFlowingSec)
                return { Verdict::Wait, "loading" };
            if (in.movieQuietSec < kMovieQuietSec)
                return { Verdict::Wait, "a movie is playing" };
            if (in.uiBusy)
                return { Verdict::Wait, "another panel is open" };
            if (in.idleSec < kIdleSec)
                return { Verdict::Wait, "the controls are in use (playing)" };
            return { Verdict::Show, "" };
        }

        // What it says (the approved wording, 2026-12-11).
        static constexpr const char* kTitle = "SpeedBreaker's settings";

        static const char* Text(Platform platform)
        {
            switch (platform)
            {
            case Platform::Windows:
            case Platform::LinuxDesktop:
                return "Press F1 to open SpeedBreaker's settings, or Back + Start together on a controller (View + Menu on "
                       "newer Xbox controllers). The game pauses while they're open.";
            case Platform::Mac:
                return "Press Command and comma (Cmd+,) to open SpeedBreaker's settings, or Back + Start together on a "
                       "controller (View + Menu on newer Xbox controllers). The game pauses while they're open.";
            case Platform::GameMode:
                return "Press Back + Start together on your controller to open SpeedBreaker's settings (View + Menu on "
                       "newer Xbox controllers), or F1 on a keyboard. The game pauses while they're open.";
            case Platform::SteamDeck:
                return "Hold View (two squares, left of the screen) and press Menu (three lines, right of the screen) to "
                       "open SpeedBreaker's settings, or tap the screen with three fingers. The game pauses while they're open.";
            case Platform::SteamFrame:
                return "Press Menu + View together to open SpeedBreaker's settings. The game pauses while they're open.";
            case Platform::IPhoneIPad:
                return "Tap the screen with three fingers to open SpeedBreaker's settings, or press View + Menu together on "
                       "your controller. The game pauses while they're open.";
            case Platform::Android:
                return "Tap the screen with three fingers to open SpeedBreaker's settings, or press Back + Start together "
                       "on your controller. The game pauses while they're open.";
            }
            return "";
        }

        static const char* Name(Platform platform)
        {
            switch (platform)
            {
            case Platform::Windows: return "Windows";
            case Platform::Mac: return "macOS";
            case Platform::LinuxDesktop: return "a Linux desktop";
            case Platform::GameMode: return "SteamOS Game Mode";
            case Platform::SteamDeck: return "Steam Deck";
            case Platform::SteamFrame: return "Steam Frame";
            case Platform::IPhoneIPad: return "iPhone or iPad";
            case Platform::Android: return "Android";
            }
            return "";
        }

        // Pure: the platform from what the machine says (a Steam Deck is DMI
        // vendor "Valve" with product "Jupiter", LCD, or "Galileo", OLED).
        static Platform PlatformOf(bool windows, bool mac, bool ios, bool android, bool linuxArm64, bool gameMode,
            const std::string& dmiVendor, const std::string& dmiProduct)
        {
            if (windows)
                return Platform::Windows;
            if (ios)
                return Platform::IPhoneIPad;
            if (mac)
                return Platform::Mac;
            if (android)
                return Platform::Android;
            if (linuxArm64)
                return Platform::SteamFrame;
            if (dmiVendor == "Valve" && (dmiProduct == "Jupiter" || dmiProduct == "Galileo"))
                return Platform::SteamDeck;
            return gameMode ? Platform::GameMode : Platform::LinuxDesktop;
        }

        // This machine's (`gameMode`: the presenter's SteamOS Game Mode).
        static Platform ThisPlatform(bool gameMode)
        {
            bool windows = false, mac = false, ios = false, android = false, linuxArm64 = false;
            std::string vendor, product;
#if defined(_WIN32)
            windows = true;
#elif defined(__APPLE__) && TARGET_OS_IOS
            ios = true;
#elif defined(__APPLE__)
            mac = true;
#elif defined(__ANDROID__)
            android = true;
#elif defined(__linux__)
#if defined(__aarch64__)
            linuxArm64 = true;
#endif
            vendor = DmiLine("/sys/class/dmi/id/sys_vendor");
            product = DmiLine("/sys/class/dmi/id/product_name");
#endif
            return PlatformOf(windows, mac, ios, android, linuxArm64, gameMode, vendor, product);
        }

        // One line of a /sys/class/dmi/id file, trailing newline and spaces
        // cut; "" when it can't be read.
        static std::string DmiLine(const char* path)
        {
            std::string v;
            if (FILE* f = std::fopen(path, "r"))
            {
                char buf[64] = {};
                if (std::fgets(buf, sizeof buf, f))
                    v = buf;
                std::fclose(f);
            }
            while (!v.empty() && (v.back() == '\n' || v.back() == ' '))
                v.pop_back();
            return v;
        }
    };
}

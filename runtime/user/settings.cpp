// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See settings.h.
#include "settings.h"
#include <user/paths.h>
#include <user/version_check.h>  // MigrateShadowResolution: last_version against 0.2.4
#include <game/controller_keys.h>    // Per-operation keyboard controls & legacy v0.2.8 migration
#include <game/controller_layout.h>  // GitHub #27 Controller layout options
#include <game/language.h>  // Settings > Game > Language: the languages
#include <hid/key_map.h>    // All 24 Xbox 360 hardware controls for [controller] options
#include <ui/quit_game.h>  // Main Menu Quit: kOffered

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstddef>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <iterator>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <fcntl.h>
#include <sys/stat.h>
#ifdef _WIN32
#include <platform/os.h>
#else
#include <unistd.h>
#endif

#include <platform/file_io.h>
#ifdef __APPLE__
#include <TargetConditionals.h>  // TARGET_OS_IOS: __APPLE__ alone means macOS or iOS
#endif

#include "key_names.h"  // the Key options: the keys and their names in the file

// toml++ (header-only), as vendored by XenonRecomp. The fallback path keeps
// this file building before runtime/CMakeLists.txt adds the include
// directory (the runtime globs every .cpp under runtime/).
// Its v3.4 literal operators warn under clang 20+ unless it's a system header.
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunknown-warning-option"
#pragma clang diagnostic ignored "-Wdeprecated-literal-operator"
#if __has_include(<toml++/toml.hpp>)
#include <toml++/toml.hpp>
#else
#include "../../tools/XenonRecomp/thirdparty/tomlplusplus/include/toml++/toml.hpp"
#endif
#pragma clang diagnostic pop

namespace settings
{
    namespace
    {
        // FSR 1 isn't offered on iPhone and iPad: its EASU pass costs an
        // Apple GPU 2-3x the bicubic pass, and a phone's 1x picture is
        // enlarged about 2x every frame. Without the entry, "fsr1" in
        // settings.toml or NFSMW_SCALING reads as unknown (bicubic), so the
        // presenter never makes an FSR 1 shader or pipeline there (it makes
        // them only for a frame whose pass is FSR 1: video/upscale.h).
#if defined(__APPLE__) && TARGET_OS_IOS
        constexpr bool kFsr1Offered = false;
#else
        constexpr bool kFsr1Offered = true;
#endif
        constexpr EnumEntry kScalingEntries[] = {
            { int32_t(ScalingMode::Bicubic), "bicubic", "Bicubic" },
            { int32_t(ScalingMode::Linear), "linear", "Bilinear" },
#if !(defined(__APPLE__) && TARGET_OS_IOS)
            { int32_t(ScalingMode::Fsr1), "fsr1", "FSR 1" },
#endif
        };

        // Frame Rate: the game's frames per second (60, or 30 on a GPU that
        // can't hold 60: one guest vblank every other refresh, two world
        // steps a frame, so the game keeps its speed). Auto switches between
        // the two (video/frame_rate.h). First, as the other Autos are.
        constexpr EnumEntry kFrameRateEntries[] = {
            { kFrameRateAuto, "auto", "Auto" },
            { 60, "60", "60 fps" },
            { 30, "30", "30 fps" },
        };

        // Screen Resolution (iOS): the drawables at this percentage of the
        // screen's pixels each way (video/presenter.cpp's present scale).
        constexpr EnumEntry kPresentScaleEntries[] = {
            { 100, "100", "Full" },
            { 75, "75", "75%" },
        };

        // An iOS app always has the whole screen (video::FullscreenLocked):
        // the Fullscreen row would change nothing there.
#if defined(__APPLE__) && TARGET_OS_IOS
        constexpr bool kFullscreenHidden = true;
#elif defined(__ANDROID__)
        // An Android app too: SDL's fullscreen window is immersive there (no
        // status or navigation bar).
        constexpr bool kFullscreenHidden = true;
#else
        constexpr bool kFullscreenHidden = false;
#endif
        // Screen Resolution scales an iOS view (Core Animation scales it up
        // to the screen); elsewhere the window's size is the player's.
#ifdef __ANDROID__
        constexpr bool kPresentScaleHidden = true;
#else
        constexpr bool kPresentScaleHidden = !kFullscreenHidden;
#endif

        // Smooth Motion's description: the screens it draws for (video::HfrOffered).
#if defined(__APPLE__)
        constexpr const char* kSmoothMotionDescription = "Up to 120 fps on a 120 Hz screen (ProMotion): the game still runs at 60 steps a second, and a picture between each two is drawn from the poses either side. A little more delay and power. Heavy scenes drop to an even 60 for a while; off at 30 fps.";
#else
        constexpr const char* kSmoothMotionDescription = "Up to 120 fps on a 120 Hz screen, or 90 on a 90 Hz one (not on a Steam Deck): the game still runs at 60 steps a second, and a picture between each two is drawn from the poses either side. A little more delay and power. Heavy scenes drop to an even 60 for a while; off at 30 fps and with variable refresh.";
#endif

        // Settings > Game > Language: game/language.h's table, in its order.
        constexpr auto kLanguageEntries = [] {
            std::array<EnumEntry, std::size(game::language::kLanguages)> entries {};
            for (size_t i = 0; i < entries.size(); i++)
                entries[i] = { game::language::kLanguages[i].id, game::language::kLanguages[i].token, game::language::kLanguages[i].name };
            return entries;
        }();
        // The game folder can't be reached on iPhone and iPad, and the
        // installed files decide what a language gives (the note under the
        // row): the row isn't shown there.
#if defined(__APPLE__) && TARGET_OS_IOS
        constexpr bool kLanguageHidden = true;
#else
        constexpr bool kLanguageHidden = false;
#endif

        // HDR Output: on a Mac (EDR, or HDR10) and on Linux, SteamOS and
        // Windows (HDR10, where the system is in HDR: the presenter offers
        // it only on a surface that has an HDR10 format). Not on iOS (the
        // layer would need poking itself) or Android. HDR Format chooses
        // between EDR and HDR10, so only a Mac shows it.
#if (defined(__APPLE__) && TARGET_OS_IOS) || defined(__ANDROID__)
        constexpr bool kHdrHidden = true;
#else
        constexpr bool kHdrHidden = false;
#endif
#if defined(__APPLE__) && !TARGET_OS_IOS
        constexpr bool kHdrFormatHidden = false;
#else
        constexpr bool kHdrFormatHidden = true;
#endif

        constexpr EnumEntry kHdrFormatEntries[] = {
            { 0, "auto", "Auto" },
            { 1, "edr", "Extended Linear" },
            { 2, "hdr10", "HDR10 (PQ)" },
        };

        constexpr EnumEntry kHdrStrengthEntries[] = {
            { 2, "2x", "2x" },
            { 3, "3x", "3x" },
            { 4, "4x", "4x" },
        };

        constexpr EnumEntry kHdrPaperWhiteEntries[] = {
            { 0, "auto", "Auto" },
            { 100, "100", "100 nits" },
            { 200, "200", "200 nits" },
            { 300, "300", "300 nits" },
            { 400, "400", "400 nits" },
        };

        constexpr EnumEntry kIntroVideosEntries[] = {
            { int32_t(IntroVideos::Original), "original", "Original videos" },
            { int32_t(IntroVideos::EaLogoOnly), "ea_logo_only", "Play EA logo only" },
            { int32_t(IntroVideos::SkipEaHd), "skip_ea_hd", "Skip EA HD bumper" },
            { int32_t(IntroVideos::SkipAll), "skip_all", "Skip every intro video" },
        };

        constexpr EnumEntry kGamepadPromptsEntries[] = {
            { int32_t(GamepadPrompts::Original), "original", "Xbox 360 (Original)" },
            { int32_t(GamepadPrompts::Xbox360), "xbox_360", "Xbox 360 (HD)" },
            { int32_t(GamepadPrompts::XboxOne), "xbox_one", "Xbox One™" },
            { int32_t(GamepadPrompts::Ps3), "ps3", "PlayStation®3" },
            { int32_t(GamepadPrompts::Ps4), "ps4", "PlayStation®4" },
            { int32_t(GamepadPrompts::Switch), "switch", "Nintendo Switch™" },
        };

        // Controls > Controller (GitHub #27): every pad input an action can be on
        // (game/controller_layout.h's Input, its token and label).
        constexpr auto kPadInputEntries = [] {
            std::array<EnumEntry, game::controller::kInputs> entries{};
            for (size_t i = 0; i < game::controller::kInputs; i++)
            {
                const auto& in = game::controller::kInputTable[i];
                entries[i] = { int32_t(i), in.token, in.label };
            }
            return entries;
        }();

        // One #27 action's row: hidden (the page draws its own cells), live.
        constexpr Option PadOption(Id id, const char* key, const char* label, const char* description, const char* env)
        {
            const auto& a = game::controller::kActionTable[size_t(id) - size_t(Id::PadGas)];
            return { .id = id, .category = Category::Controls, .type = Type::Enum, .apply = Apply::Live, .hidden = true,
                     .table = "controller", .key = key, .label = label, .description = description, .env = env,
                     .defaultValue = double(int32_t(a.defaultInput)), .entries = kPadInputEntries };
        }

        constexpr auto kPadSecondaryInputEntries = [] {
            std::array<EnumEntry, game::controller::kInputs + 1> entries{};
            for (size_t i = 0; i < game::controller::kInputs; i++)
                entries[i] = kPadInputEntries[i];
            entries[game::controller::kInputs] = { int32_t(game::controller::Input::Count), "none", "none" };
            return entries;
        }();

        constexpr Option PadSecondaryOption(Id id, const char* key, const char* label, const char* description, const char* env)
        {
            return { .id = id, .category = Category::Controls, .type = Type::Enum, .apply = Apply::Live, .hidden = true,
                     .table = "controller", .key = key, .label = label, .description = description, .env = env,
                     .defaultValue = double(int32_t(game::controller::Input::Count)), .entries = kPadSecondaryInputEntries };
        }

        // Non-#27 controller overrides: all 24 Xbox 360 hardware controls plus
        // "default" (Primary: follow active Control Type) or "none" (Secondary).
        constexpr std::array<const char*, hid::keymap::kControls> kPadFullTokens = {
            "rt", "lt",
            "ls_left", "ls_right", "ls_up", "ls_down",
            "a", "b", "x", "y", "lb", "rb",
            "dpad_up", "dpad_down", "dpad_left", "dpad_right",
            "start", "back",
            "rs_up", "rs_down", "rs_left", "rs_right",
            "ls_click", "rs_click",
        };

        constexpr std::array<EnumEntry, hid::keymap::kControls + 1> MakePadFullEntries(const char* unsetToken, const char* unsetLabel)
        {
            std::array<EnumEntry, hid::keymap::kControls + 1> entries{};
            for (size_t i = 0; i < hid::keymap::kControls; i++)
                entries[i] = { int32_t(i), kPadFullTokens[i], hid::keymap::kControlTable[i].label };
            entries[hid::keymap::kControls] = { int32_t(hid::keymap::Control::Count), unsetToken, unsetLabel };
            return entries;
        }

        constexpr auto kPadFullPrimaryEntries = MakePadFullEntries("default", "Default");
        constexpr auto kPadFullSecondaryEntries = MakePadFullEntries("none", "none");

        constexpr Option PadFullPrimaryOption(Id id, const char* key, const char* label, const char* description, const char* env)
        {
            return { .id = id, .category = Category::Controls, .type = Type::Enum, .apply = Apply::Live, .hidden = true,
                     .table = "controller", .key = key, .label = label, .description = description, .env = env,
                     .defaultValue = double(int32_t(hid::keymap::Control::Count)), .entries = kPadFullPrimaryEntries };
        }

        constexpr Option PadFullSecondaryOption(Id id, const char* key, const char* label, const char* description, const char* env)
        {
            return { .id = id, .category = Category::Controls, .type = Type::Enum, .apply = Apply::Live, .hidden = true,
                     .table = "controller", .key = key, .label = label, .description = description, .env = env,
                     .defaultValue = double(int32_t(hid::keymap::Control::Count)), .entries = kPadFullSecondaryEntries };
        }

        constexpr EnumEntry kSubtitlesEntries[] = {
            { int32_t(Subtitles::Auto), "auto", "Auto" },
            { int32_t(Subtitles::ForceOn), "force_on", "Force On" },
            { int32_t(Subtitles::ForceOff), "force_off", "Force Off" },
        };

        constexpr EnumEntry kMirrorInChaseCamsEntries[] = {
            { int32_t(MirrorInChaseCams::Shown), "shown", "Shown" },
            { int32_t(MirrorInChaseCams::Hidden), "hidden", "Hidden" },
        };

        constexpr EnumEntry kTipsOnLoadscreensEntries[] = {
            { int32_t(TipsOnLoadscreens::Shown), "shown", "Shown" },
            { int32_t(TipsOnLoadscreens::Hidden), "hidden", "Hidden" },
        };

        constexpr EnumEntry kAspectEntries[] = {
            { int32_t(AspectMode::Auto), "auto", "Fill Screen" },
            { int32_t(AspectMode::Widescreen), "16:9", "16:9" },
        };

        // The scale in half steps (settings.h); the tokens are what
        // settings.toml and NFSMW_RESOLUTION hold, so older files read as
        // before.
        constexpr EnumEntry kResolutionEntries[] = {
            { kResolutionAuto, "auto", "Auto" },
            { 1, "0.75x", "0.75x (540p)" },
            { 2, "1x", "1x (720p)" },
            { 3, "1.5x", "1.5x (1080p)" },
            { 4, "2x", "2x (1440p)" },
            { 6, "3x", "3x (2160p)" },
        };

        constexpr EnumEntry kShadowResolutionEntries[] = {
            { kShadowResolutionAuto, "auto", "Auto" },
            { 2, "1x", "1x (1600x1600)" },
            { 3, "1.5x", "1.5x (2400x2400)" },
            { 4, "2x", "2x (3200x3200)" },
        };

        constexpr EnumEntry kMotionBlurEntries[] = {
            { kMotionBlurOriginal, "original", "Original" },
            { kMotionBlurOff, "off", "Off" },
            { kMotionBlurPerObject, "per_object", "Per-object" },
        };

        constexpr EnumEntry kMotionBlurShutterEntries[] = {
            { kMotionBlurShutterShort, "short", "Short" },
            { kMotionBlurShutterLong, "long", "Long" },
        };

        constexpr EnumEntry kShadowEdgesEntries[] = {
            { int32_t(ShadowEdgesMode::Auto), "auto", "Auto" },
            { int32_t(ShadowEdgesMode::Smooth), "smooth", "Smooth" },
            { int32_t(ShadowEdgesMode::Classic), "classic", "Classic" },
        };

        constexpr EnumEntry kMovieUpscalingEntries[] = {
            { int32_t(MovieUpscalingMode::Original), "original", "Original" },
            { int32_t(MovieUpscalingMode::Sharper), "sharper", "Sharper" },
        };

        constexpr EnumEntry kAnisotropyEntries[] = {
            { kAnisotropyAuto, "auto", "Auto" },
            { 1, "off", "Off" },
            { 2, "2x", "2x" },
            { 4, "4x", "4x" },
            { 8, "8x", "8x" },
            { 16, "16x", "16x" },
            { kAnisotropyGame, "game", "Original" },
        };

        // Settings > Wheel > Steering Range: the degrees of the wheel's
        // turn that reach full lock, of the 900 a G29 and its family turn
        // (hid/wheel_map.h). 0: all of it, whatever the wheel turns.
        constexpr EnumEntry kSteeringRangeEntries[] = {
            { 180, "180", "180" },
            { 270, "270", "270" },
            { 360, "360", "360" },
            { 450, "450", "450" },
            { 540, "540", "540" },
            { 720, "720", "720" },
            { 900, "900", "900" },
            { 0, "all", "All" },
        };

        // One of the wheel's axes, as the device numbers them: what
        // Settings > Wheel > Calibrate assigned. Hidden (the page's own row
        // shows them, and shows them being pressed), and -1 by default:
        // hid/wheel_map.h's Detect then works it out from the device.
        constexpr Option WheelAxis(Id id, const char* key, const char* label, const char* env)
        {
            return { .id = id, .category = Category::Wheel, .type = Type::Int, .apply = Apply::Live, .hidden = true,
                     .table = "wheel", .key = key, .label = label,
                     .description = "Which of the wheel's axes this is, as the device numbers them. -1: from the device.",
                     .env = env, .defaultValue = -1, .min = -1, .max = 31, .step = 1 };
        }

        // One end of a pedal's travel, as Settings > Wheel > Calibrate
        // measured it (hidden). Equal ends: not measured.
        constexpr Option WheelPoint(Id id, const char* key, const char* label, const char* env)
        {
            return { .id = id, .category = Category::Wheel, .type = Type::Int, .apply = Apply::Live, .hidden = true,
                     .table = "wheel", .key = key, .label = label,
                     .description = "What the pedal's axis reads there, as Calibrate measured it.",
                     .env = env, .defaultValue = 0, .min = -32768, .max = 32767, .step = 1 };
        }

        // The joystick button Settings > Wheel > Calibrate gave a pad
        // control (hidden). -1: none, and the wheel's model decides.
        constexpr Option WheelButton(Id id, const char* key, const char* label, const char* env)
        {
            return { .id = id, .category = Category::Wheel, .type = Type::Int, .apply = Apply::Live, .hidden = true,
                     .table = "wheel", .key = key, .label = label,
                     .description = "Which of the wheel's buttons this control is, as Calibrate recorded it.",
                     .env = env, .defaultValue = -1, .min = -1, .max = 255, .step = 1 };
        }

        // A Controls row's key: the key (user/key_names.h, by its name
        // there) that drives one operation. Two per operation, the
        // second named <key>_2 with the same label. No environment
        // variable: 76 of them would clutter the file's comments for nobody.
        constexpr Option KeyOption(Id id, const char* key, const char* label, const char* description, const char* token)
        {
            return { .id = id, .category = Category::Controls, .type = Type::Key, .apply = Apply::Live,
                     .table = "keys", .key = key, .label = label, .description = description, .env = nullptr,
                     .defaultValue = double(keynames::Code(token)) };
        }

        constexpr Option KeyOption2(Id id, const char* key, const char* label, const char* token)
        {
            return KeyOption(id, key, label, "A second key for the same operation, or none.", token);
        }

        // A stored or offered value as a key code: kUnknown unless it's a
        // whole number the key table knows (none included).
        constexpr uint16_t KeyCode(double v)
        {
            if (!(v >= 0 && v < double(keynames::kUnknown)) || v != uint16_t(v))
                return keynames::kUnknown;
            return keynames::Known(uint16_t(v)) ? uint16_t(v) : keynames::kUnknown;
        }

        // Defaults are what the runtime did before settings existed, so an
        // empty settings.toml changes nothing.
        constexpr Option kOptions[] = {
            // Video
            { .id = Id::Fullscreen, .category = Category::Display, .type = Type::Bool, .apply = Apply::Live, .hidden = kFullscreenHidden,
              .table = "video", .key = "fullscreen", .label = "Fullscreen",
              .description = "Fill the screen with a borderless window. Off: a resizable window.",
              .env = "NFSMW_FULLSCREEN", .defaultValue = 0 },
            { .id = Id::VSync, .category = Category::Display, .type = Type::Bool, .apply = Apply::Live,
              .table = "video", .key = "vsync", .label = "V-Sync",
              .description = "Show each frame on a display refresh. Off can tear, but frames appear sooner.",
              .env = "NFSMW_VSYNC", .defaultValue = 1 },
            { .id = Id::FrameRate, .category = Category::Display, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "frame_rate", .label = "Frame Rate",
              .description = "Auto: 60, or 30 while the device is hot or can't hold 60. A steady 30 feels smoother than a shaky 60 (the Steam Frame's headset). The game keeps its speed.",
              .env = "NFSMW_FRAME_RATE", .defaultValue = 60, .entries = kFrameRateEntries },
            // HFR (game/hfr.h): pictures between the 60 steps. At launch: the
            // game's command buffers are sized for it when its device is made.
            { .id = Id::SmoothMotion, .category = Category::Display, .type = Type::Bool, .apply = Apply::Restart,
              .table = "video", .key = "smooth_motion", .label = "Smooth Motion",
              .description = kSmoothMotionDescription,
              .env = "NFSMW_HFR", .defaultValue = 0 },
            { .id = Id::PresentScale, .category = Category::Display, .type = Type::Enum, .apply = Apply::Live, .hidden = kPresentScaleHidden,
              .table = "video", .key = "present_scale", .label = "Screen Resolution",
              .description = "75%: the picture and these menus at 3/4 of the screen's resolution each way, scaled up by iOS: a little softer, a little less GPU work.",
              .env = "NFSMW_SCREEN_RESOLUTION", .defaultValue = 100, .entries = kPresentScaleEntries },
            { .id = Id::AntiAliasing, .category = Category::Graphics, .type = Type::Bool, .apply = Apply::Live,
              .table = "video", .key = "anti_aliasing", .label = "Anti-Aliasing",
              .description = "Smooth jagged edges (the 360 used 2x MSAA; this is an FXAA-style pass).",
              .env = "NFSMW_AA", .defaultValue = 1 },
            { .id = Id::Scaling, .category = Category::Graphics, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "scaling", .label = "Upscaling",
              .description = kFsr1Offered
                  ? "How the game's picture is enlarged to the window. Bicubic is sharp, bilinear softer. FSR 1 (AMD FidelityFX Super Resolution 1) keeps curves, wires and diagonals smooth when the window is much larger than the Internal Resolution (1x on a 1440p or 4K screen), for a little more GPU time."
                  : "How the game's picture is enlarged to the screen. Bicubic is sharp, bilinear softer.",
              .env = "NFSMW_SCALING", .defaultValue = double(ScalingMode::Bicubic), .entries = kScalingEntries },
            { .id = Id::AspectRatio, .category = Category::Display, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "aspect_ratio", .label = "Aspect Ratio",
              .description = "Fill other screen shapes: a wider view on an ultrawide, a taller one on a Steam Deck or a 4:3 iPad, the HUD at 16:9. Or 16:9 with bars.",
              .env = "NFSMW_ASPECT", .defaultValue = double(AspectMode::Auto), .entries = kAspectEntries },
            // Brightness: a power curve on the game's picture, -5..+5 (video/display_tone.h).
            { .id = Id::Brightness, .category = Category::Display, .type = Type::Int, .apply = Apply::Live,
              .table = "video", .key = "brightness", .label = "Brightness",
              .description = "Lighter or darker shadows and mid-tones, a gentle step at a time, as a TV's brightness. Black and white stay put. 0 is the original picture.",
              .env = "NFSMW_BRIGHTNESS", .defaultValue = 0, .min = -5, .max = 5, .step = 1 },
            { .id = Id::DisplayGamma, .category = Category::Display, .type = Type::Bool, .apply = Apply::Live,
              .table = "video", .key = "xbox_display_gamma", .label = "Xbox 360 Display Gamma",
              .description = "The gamma ramp the game itself sets for a real Xbox 360's TV output: a little deeper shadows and brighter mid-tones, as on the console. Off: the flatter picture of SpeedBreaker 0.1.3 and earlier.",
              .env = "NFSMW_DISPLAY_GAMMA", .defaultValue = 1 },
            { .id = Id::CoolerColors, .category = Category::Display, .type = Type::Bool, .apply = Apply::Live,
              .table = "video", .key = "cooler_colors", .label = "Cooler Colors",
              .description = "A cooler picture with less of the game's yellow: blue raised, red and green lowered a little, over the whole game picture (menus and movies too). Off: the game's own colors, as on the Xbox 360.",
              .env = "NFSMW_COOLER_COLORS", .defaultValue = 0 },
            { .id = Id::Hdr, .category = Category::Display, .type = Type::Bool, .apply = Apply::Live, .hidden = kHdrHidden,
              .table = "video", .key = "hdr", .label = "HDR Output",
              .description = "Brighter highlights on an HDR display (extended dynamic range). The game's own picture, including its front end, follows the highlights; this settings overlay stays at standard brightness. Off: the standard-range picture.",
              .env = "NFSMW_HDR", .defaultValue = 0 },
            { .id = Id::HdrFormat, .category = Category::Display, .type = Type::Enum, .apply = Apply::Live, .hidden = kHdrFormatHidden,
              .table = "video", .key = "hdr_format", .label = "HDR Format",
              .description = "How HDR is sent. Auto: Extended Linear on a display that reports HDR capability, otherwise standard range. HDR10 (PQ) sends the PQ signal and metadata; the display's HDR mode still follows macOS.",
              .env = "NFSMW_HDR_FORMAT", .defaultValue = 0, .entries = kHdrFormatEntries },
            { .id = Id::HdrStrength, .category = Category::Display, .type = Type::Enum, .apply = Apply::Live, .hidden = kHdrHidden,
              .table = "video", .key = "hdr_strength", .label = "HDR Strength",
              .description = "How far white and highlights go above SDR white: 2x by default, 3x, or 4x. A frame that is mostly white is dimmed toward SDR automatically, so a boot flash or a full-screen logo does not become a 4x flash.",
              .env = "NFSMW_HDR_STRENGTH", .defaultValue = 2, .entries = kHdrStrengthEntries },
            { .id = Id::HdrPaperWhite, .category = Category::Display, .type = Type::Enum, .apply = Apply::Live, .hidden = kHdrHidden,
              .table = "video", .key = "hdr_paper_white", .label = "HDR Paper White",
              .description = "How bright the game's ordinary white is in HDR10, in nits; highlights go HDR Strength times above it. Auto matches the system: 400 on SteamOS and the Steam Deck, 200 on Windows and Linux, 100 on a Mac. Raise it if HDR looks dimmer than the game in SDR.",
              .env = "NFSMW_HDR_PAPER_WHITE", .defaultValue = 0, .entries = kHdrPaperWhiteEntries },
            { .id = Id::Sharpening, .category = Category::Graphics, .type = Type::Float, .apply = Apply::Live,
              .table = "video", .key = "sharpening", .label = "Sharpening",
              .description = kFsr1Offered
                  ? "Extra sharpness for bicubic and FSR 1 upscaling (for FSR 1, the share of its sharpening pass's full strength). 0 turns it off."
                  : "Extra sharpness for bicubic upscaling. 0 turns it off.",
              .env = "NFSMW_SHARPEN", .defaultValue = 0.3, .min = 0, .max = 1, .step = 0.05 },
            { .id = Id::Anisotropy, .category = Category::Graphics, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "anisotropic_filtering", .label = "Anisotropic Filtering",
              .description = "Keeps roads and walls sharp at a distance. Auto: 16x on a dedicated GPU or an M-series iPad, 4x on other integrated ones.",
              .env = "NFSMW_ANISOTROPY", .defaultValue = kAnisotropyAuto, .min = 1, .max = 16, .entries = kAnisotropyEntries },
            { .id = Id::Mipmaps, .category = Category::Graphics, .type = Type::Bool, .apply = Apply::Live,
              .table = "video", .key = "mipmaps", .label = "Mipmaps",
              .description = "Use the game's smaller textures in the distance, so they don't shimmer.",
              .env = "NFSMW_TEXTURE_MIPS", .defaultValue = 1 },
            { .id = Id::InternalResolution, .category = Category::Graphics, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "internal_resolution", .label = "Internal Resolution",
              .description = "Render the 3D scene above the 360's 720p, or below it: 0.75x is softer and lighter work for a slow GPU. 1.5x is 1080p, a little over half the pixels of 2x. On a screen of another shape filled by Fill Screen, each step renders that shape: 1x on a Steam Deck is its own 1280x800. Auto: from the screen (1440p: 2x; a Steam Deck: its 1280x800).",
              .env = "NFSMW_RESOLUTION", .defaultValue = kResolutionAuto, .entries = kResolutionEntries },
            { .id = Id::ShadowResolution, .category = Category::Graphics, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "shadow_resolution", .label = "Shadow Resolution",
              .description = "Sharper sun shadows: draw the game's 1600x1600 shadow map at 1.5x or 2x. 1x is the 360's map, spread over the whole picture so shadows reach its sides, which makes them a little softer than on the 360. Higher settings use more GPU time and memory. Auto: 2x when Internal Resolution renders at 2x or more (on a Mac, a wider 3600x1600 map instead: as sharp across the picture for less GPU time), otherwise 1x, or a smaller 1200x1200 map on Intel's built-in graphics when Internal Resolution is 0.75x; always 1x on Steam Deck and Steam Frame.",
              .env = "NFSMW_SHADOW_RESOLUTION", .defaultValue = kShadowResolutionDefault, .entries = kShadowResolutionEntries },
            // Shadow Edges (gpu/shadow_auto.h ShadowEdgesSmooth): the receivers' PCF or the 360's tests, switched live.
            { .id = Id::ShadowEdges, .category = Category::Graphics, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "shadow_edges", .label = "Shadow Edges",
              .description = "Smooth softens the stair steps along sun shadow edges: each shadow test is blended across the shadow map's texels instead of switching at once. Classic: the edges as the 360 drew them. Smooth costs a little GPU time, and on a Steam Deck the busiest city scenes can then drop an occasional frame. Auto: Classic on a Steam Deck, Smooth everywhere else.",
              .env = "NFSMW_SHADOW_EDGES", .defaultValue = double(ShadowEdgesMode::Auto), .entries = kShadowEdgesEntries },
            // Sharper UI (gpu/sharp_ui.h): front-end draws only, above 1x.
            { .id = Id::SharpUi, .category = Category::Graphics, .type = Type::Bool, .apply = Apply::Live,
              .table = "video", .key = "sharper_ui", .label = "Sharper UI",
              .description = "Crisper menu and HUD text and icons above 1x Internal Resolution: the game's small UI art is enlarged with a sharper filter instead of a blur. Layout and colors are unchanged. Off: as before.",
              .env = "NFSMW_SHARP_UI", .defaultValue = 1 },
            // Movie Upscaling (video/upscale.h MoviePass): while a movie plays at 1x or below.
            { .id = Id::MovieUpscaling, .category = Category::Graphics, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "movie_upscaling", .label = "Movie Upscaling",
              .description = kFsr1Offered
                  ? "How the game's 720p movies are enlarged. Sharper: a sharper filter where the movie is drawn into a higher Internal Resolution, FSR 1's edge-aware upscale where it reaches the screen at 1x or below, for cleaner edges and text. Original: as before."
                  : "How the game's 720p movies are enlarged. Sharper: a sharper filter where the movie is drawn into a higher Internal Resolution, a Lanczos filter where it reaches the screen at 1x or below. Original: as before.",
              .env = "NFSMW_MOVIE_UPSCALE", .defaultValue = double(MovieUpscalingMode::Sharper), .entries = kMovieUpscalingEntries },
            { .id = Id::MotionBlur, .category = Category::Graphics, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "motion_blur", .label = "Motion Blur",
              .description = "The game's screen-wide blur at speed and while boosting. Off removes it and keeps the rest of the picture. Per-object (experimental) blurs along each object's own motion, the camera's and the vehicles', instead.",
              .env = "NFSMW_MOTION_BLUR", .defaultValue = kMotionBlurOriginal, .entries = kMotionBlurEntries },
            { .id = Id::MotionBlurShutter, .category = Category::Graphics, .type = Type::Enum, .apply = Apply::Live,
              .table = "video", .key = "motion_blur_shutter", .label = "Shutter Speed",
              .description = "Per-object blur only. Short uses 0.4 frames of motion (0.6 during nitrous), suited to 60 fps. Long uses 0.6 frames (1.0 during nitrous) for stronger trails at 30 fps. Exposure follows the frame interval; this does not change the frame rate. Original and Off are unchanged.",
              .env = "NFSMW_MOTION_BLUR_SHUTTER", .defaultValue = kMotionBlurShutterShort, .entries = kMotionBlurShutterEntries },
            { .id = Id::WindowWidth, .category = Category::Display, .type = Type::Int, .apply = Apply::Restart, .hidden = true,
              .table = "video", .key = "window_width", .label = "Window Width",
              .description = "The window's width when the game starts.",
              .env = "NFSMW_WINDOW", .envField = 1, .defaultValue = 1280, .min = 320, .max = 16384, .step = 1, .unit = "px" },
            { .id = Id::WindowHeight, .category = Category::Display, .type = Type::Int, .apply = Apply::Restart, .hidden = true,
              .table = "video", .key = "window_height", .label = "Window Height",
              .description = "The window's height when the game starts.",
              .env = "NFSMW_WINDOW", .envField = 2, .defaultValue = 720, .min = 200, .max = 16384, .step = 1, .unit = "px" },
            { .id = Id::ShadowResolutionVersion, .category = Category::Graphics, .type = Type::Int, .apply = Apply::Live, .hidden = true,
              .table = "video", .key = "shadow_resolution_version", .label = "Shadow Resolution Version",
              .description = "1 once a Shadow Resolution of 1x from before v0.2.4 (then the default) became Auto; 0 otherwise.",
              .env = "NFSMW_SHADOW_RESOLUTION_VERSION", .defaultValue = 0, .min = 0, .max = 1, .step = 1 },
            // Audio
            { .id = Id::MasterVolume, .category = Category::Audio, .type = Type::Int, .apply = Apply::Live,
              .table = "audio", .key = "master_volume", .label = "Master Volume",
              .description = "The volume of all game audio.",
              .env = "NFSMW_VOLUME", .defaultValue = 100, .min = 0, .max = 100, .step = 5, .unit = "%" },
            { .id = Id::Mute, .category = Category::Audio, .type = Type::Bool, .apply = Apply::Live,
              .table = "audio", .key = "mute", .label = "Mute",
              .description = "Silence all game audio.",
              .env = "NFSMW_MUTE", .defaultValue = 0 },
            { .id = Id::MuteInBackground, .category = Category::Audio, .type = Type::Bool, .apply = Apply::Live,
              .table = "audio", .key = "mute_in_background", .label = "Mute in Background",
              .description = "Silence the game while its window isn't focused.",
              .env = "NFSMW_MUTE_UNFOCUSED", .defaultValue = 0 },
            // GitHub issue #91 (apu/speaker_layout.h). Off by default: on it
            // changes what a 7.1 output plays, which nobody asked for unless
            // they turn it on; off, every output gets the 5.1 as before.
            { .id = Id::Speakers71, .category = Category::Audio, .type = Type::Bool, .apply = Apply::Live,
              .table = "audio", .key = "speakers_71", .label = "7.1 Speakers",
              .description = "The game's sound is 5.1, so on 7.1 speakers one surround pair stays silent. On: the two "
                             "surround channels play on both pairs, a little quieter each. Only 7.1 outputs change.",
              .env = "NFSMW_SPEAKERS_71", .defaultValue = 0 },
            // Input
            { .id = Id::StickDeadzone, .category = Category::Input, .type = Type::Float, .apply = Apply::Live,
              .table = "input", .key = "stick_deadzone", .label = "Stick Deadzone",
              .description = "How far a stick moves before the game sees it. Raise it if the car steers by itself.",
              .env = "NFSMW_DEADZONE", .defaultValue = 0.08, .min = 0, .max = 0.9, .step = 0.01, .unit = "%" },
            { .id = Id::TriggerDeadzone, .category = Category::Input, .type = Type::Float, .apply = Apply::Live,
              .table = "input", .key = "trigger_deadzone", .label = "Trigger Deadzone",
              .description = "How far a trigger is pressed before it counts.",
              .env = "NFSMW_TRIGGER_DEADZONE", .defaultValue = 0.02, .min = 0, .max = 0.9, .step = 0.01, .unit = "%" },
            { .id = Id::Vibration, .category = Category::Input, .type = Type::Bool, .apply = Apply::Live,
              .table = "input", .key = "vibration", .label = "Vibration",
              .description = "Controller rumble, and the knocks a steering wheel's force feedback passes on (Settings > Wheel).",
              .env = "NFSMW_VIBRATION", .defaultValue = 1 },
            { .id = Id::VibrationStrength, .category = Category::Input, .type = Type::Int, .apply = Apply::Live,
              .table = "input", .key = "vibration_strength", .label = "Vibration Strength",
              .description = "How strongly the controller rumbles: both motors at this share of what the game asks for. Below about 30%, some controllers' motors don't start for the lightest effects. Test Vibration (below) tries it.",
              .env = "NFSMW_VIBRATION_STRENGTH", .defaultValue = 100, .min = 10, .max = 100, .step = 10, .unit = "%" },
            // Wheel (Settings > Wheel; hid/wheel_map.h and hid/wheel.cpp
            // read them). The page shows only while a wheel is connected.
            { .id = Id::Wheel, .category = Category::Wheel, .type = Type::Bool, .apply = Apply::Live,
              .table = "wheel", .key = "enabled", .label = "Steering Wheel",
              .description = "Drive with a connected USB steering wheel. Off: the game ignores it and a controller or the keyboard plays, but it still works these menus.",
              .env = "NFSMW_WHEEL", .defaultValue = 1 },
            { .id = Id::SteeringRange, .category = Category::Wheel, .type = Type::Enum, .apply = Apply::Live,
              .table = "wheel", .key = "steering_range", .label = "Steering Range",
              .description = "How far you turn the wheel, lock to lock, for the car's full lock. 360 suits this game, which was made for a pad: half a turn each way. More is slower to steer; All uses the whole turn. The degrees assume a 900-degree wheel, as the G29 is.",
              .env = "NFSMW_STEERING_RANGE", .defaultValue = 360, .min = 0, .max = 900, .entries = kSteeringRangeEntries },
            { .id = Id::InvertSteering, .category = Category::Wheel, .type = Type::Bool, .apply = Apply::Live,
              .table = "wheel", .key = "invert_steering", .label = "Invert Steering",
              .description = "For a wheel whose axis runs the other way: turning left steers left again. Calibrate sets this for you.",
              .env = "NFSMW_INVERT_STEERING", .defaultValue = 0 },
            { .id = Id::SteeringDeadzone, .category = Category::Wheel, .type = Type::Float, .apply = Apply::Live,
              .table = "wheel", .key = "steering_deadzone", .label = "Steering Deadzone",
              .description = "How far the wheel turns before the game sees it. A wheel needs none; raise it only if the car pulls to one side.",
              .env = "NFSMW_STEERING_DEADZONE", .defaultValue = 0, .min = 0, .max = 0.3, .step = 0.01, .unit = "%" },
            { .id = Id::SteeringResponse, .category = Category::Wheel, .type = Type::Float, .apply = Apply::Live,
              .table = "wheel", .key = "steering_response", .label = "Steering Response",
              .description = "1.00 steers in step with the wheel, and suits most. Above 1.00 calms the centre for holding a straight, and sharpens the last of the turn. Below 1.00 makes the centre twitchy: at 0.50 the first tenth of the steering is within 2 degrees of straight.",
              .env = "NFSMW_STEERING_RESPONSE", .defaultValue = 1.0, .min = 0.5, .max = 2.0, .step = 0.05 },
            { .id = Id::ForceFeedback, .category = Category::Wheel, .type = Type::Int, .apply = Apply::Live,
              .table = "wheel", .key = "force_feedback", .label = "Force Feedback",
              .description = "How strongly the knocks the game asks for reach the wheel. Needs a wheel whose force feedback this system drives; Vibration (Input) turns it off too.",
              .env = "NFSMW_FORCE_FEEDBACK", .defaultValue = 100, .min = 0, .max = 100, .step = 5, .unit = "%" },
            { .id = Id::CenteringForce, .category = Category::Wheel, .type = Type::Int, .apply = Apply::Live,
              .table = "wheel", .key = "centering_force", .label = "Centering Force",
              .description = "How hard the wheel pulls back to straight ahead. A wheel with no spring of its own needs this; it needs force feedback too.",
              .env = "NFSMW_WHEEL_CENTERING", .defaultValue = 50, .min = 0, .max = 100, .step = 5, .unit = "%" },
            // The axes Settings > Wheel > Calibrate assigned, as the device
            // numbers them; -1: work them out from the device itself
            // (hid/wheel_map.h's Detect).
            WheelAxis(Id::WheelSteerAxis, "steer_axis", "Steering Axis", "NFSMW_WHEEL_STEER_AXIS"),
            WheelAxis(Id::WheelThrottleAxis, "throttle_axis", "Throttle Axis", "NFSMW_WHEEL_THROTTLE_AXIS"),
            WheelAxis(Id::WheelBrakeAxis, "brake_axis", "Brake Axis", "NFSMW_WHEEL_BRAKE_AXIS"),
            WheelAxis(Id::WheelClutchAxis, "clutch_axis", "Clutch Axis", "NFSMW_WHEEL_CLUTCH_AXIS"),
            WheelPoint(Id::ThrottleRest, "throttle_rest", "Throttle at Rest", "NFSMW_WHEEL_THROTTLE_REST"),
            WheelPoint(Id::ThrottleFull, "throttle_full", "Throttle Pressed", "NFSMW_WHEEL_THROTTLE_FULL"),
            WheelPoint(Id::BrakeRest, "brake_rest", "Brake at Rest", "NFSMW_WHEEL_BRAKE_REST"),
            WheelPoint(Id::BrakeFull, "brake_full", "Brake Pressed", "NFSMW_WHEEL_BRAKE_FULL"),
            WheelPoint(Id::ClutchRest, "clutch_rest", "Clutch at Rest", "NFSMW_WHEEL_CLUTCH_REST"),
            WheelPoint(Id::ClutchFull, "clutch_full", "Clutch Pressed", "NFSMW_WHEEL_CLUTCH_FULL"),
            WheelPoint(Id::SteerLeft, "steer_left", "Steering Full Left", "NFSMW_WHEEL_STEER_LEFT"),
            WheelPoint(Id::SteerRight, "steer_right", "Steering Full Right", "NFSMW_WHEEL_STEER_RIGHT"),
            WheelButton(Id::ButtonA, "button_a", "A Button", "NFSMW_WHEEL_BUTTON_A"),
            WheelButton(Id::ButtonB, "button_b", "B Button", "NFSMW_WHEEL_BUTTON_B"),
            WheelButton(Id::ButtonX, "button_x", "X Button", "NFSMW_WHEEL_BUTTON_X"),
            WheelButton(Id::ButtonY, "button_y", "Y Button", "NFSMW_WHEEL_BUTTON_Y"),
            WheelButton(Id::ButtonLB, "button_lb", "LB Button", "NFSMW_WHEEL_BUTTON_LB"),
            WheelButton(Id::ButtonRB, "button_rb", "RB Button", "NFSMW_WHEEL_BUTTON_RB"),
            WheelButton(Id::ButtonBack, "button_back", "Back Button", "NFSMW_WHEEL_BUTTON_BACK"),
            WheelButton(Id::ButtonStart, "button_start", "Start Button", "NFSMW_WHEEL_BUTTON_START"),
            WheelButton(Id::ButtonLS, "button_ls", "Left Stick Click", "NFSMW_WHEEL_BUTTON_LS"),
            WheelButton(Id::ButtonRS, "button_rs", "Right Stick Click", "NFSMW_WHEEL_BUTTON_RS"),
            WheelButton(Id::ButtonShiftUp, "button_shift_up", "Shift Up", "NFSMW_WHEEL_BUTTON_SHIFT_UP"),
            WheelButton(Id::ButtonShiftDown, "button_shift_down", "Shift Down", "NFSMW_WHEEL_BUTTON_SHIFT_DOWN"),
            { .id = Id::WheelSettingsVersion, .category = Category::Wheel, .type = Type::Int, .apply = Apply::Live, .hidden = true,
              .table = "wheel", .key = "settings_version", .label = "Wheel Settings Version",
              .description = "Which steering these Wheel settings were made with: 0 before the game's own deadzone was stepped over, 1 since.",
              .env = "NFSMW_WHEEL_SETTINGS_VERSION", .defaultValue = 0, .min = 0, .max = 1, .step = 1 },
            // Controls (Settings > Controls; game/controller_keys.h reads them by
            // Operation order). Defaults preserve v0.2.8's keys on Control Type 1.
            // Driving operations
            KeyOption(Id::KeyAccelerate, "accelerate", "Accelerate", "Throttle / gas pedal.", "w"),
            KeyOption2(Id::KeyAccelerate2, "accelerate_2", "Accelerate", "none"),
            KeyOption(Id::KeyBrake, "brake", "Brake / Reverse", "Brake, and reverse from a stop.", "s"),
            KeyOption2(Id::KeyBrake2, "brake_2", "Brake / Reverse", "none"),
            KeyOption(Id::KeySteerLeft, "steer_left", "Steer Left", "Turn left while driving.", "a"),
            KeyOption2(Id::KeySteerLeft2, "steer_left_2", "Steer Left", "left"),
            KeyOption(Id::KeySteerRight, "steer_right", "Steer Right", "Turn right while driving.", "d"),
            KeyOption2(Id::KeySteerRight2, "steer_right_2", "Steer Right", "right"),
            KeyOption(Id::KeyEbrake, "ebrake", "E-Brake", "The handbrake.", "space"),
            KeyOption2(Id::KeyEbrake2, "ebrake_2", "E-Brake", "none"),
            KeyOption(Id::KeyNitrous, "nitrous", "Nitrous", "Nitrous boost, while held.", "backspace"),
            KeyOption2(Id::KeyNitrous2, "nitrous_2", "Nitrous", "none"),
            KeyOption(Id::KeySpeedbreaker, "speedbreaker", "Speedbreaker", "Slows time briefly for tight handling.", "left_shift"),
            KeyOption2(Id::KeySpeedbreaker2, "speedbreaker_2", "Speedbreaker", "none"),
            KeyOption(Id::KeyShiftUp, "shift_up", "Shift Up", "A gear up (manual transmission).", "o"),
            KeyOption2(Id::KeyShiftUp2, "shift_up_2", "Shift Up", "none"),
            KeyOption(Id::KeyShiftDown, "shift_down", "Shift Down", "A gear down (manual transmission).", "l"),
            KeyOption2(Id::KeyShiftDown2, "shift_down_2", "Shift Down", "none"),
            KeyOption(Id::KeyCamera, "camera", "Change Camera", "The next camera view.", "e"),
            KeyOption2(Id::KeyCamera2, "camera_2", "Change Camera", "none"),
            KeyOption(Id::KeyLookBack, "look_back", "Look Back", "Looks behind the car while held.", "left_ctrl"),
            KeyOption2(Id::KeyLookBack2, "look_back_2", "Look Back", "q"),
            KeyOption(Id::KeyReset, "reset", "Reset Car", "Puts the car back on the road.", "escape"),
            KeyOption2(Id::KeyReset2, "reset_2", "Reset Car", "none"),
            // HUD operations
            KeyOption(Id::KeyPause, "pause", "Pause Game", "Open the pause menu.", "return"),
            KeyOption2(Id::KeyPause2, "pause_2", "Pause Game", "none"),
            KeyOption(Id::KeyEngage, "engage", "Enter Shop / Engage Event", "Enters the shop or starts the event at hand; in a race, the standings.", "up"),
            KeyOption2(Id::KeyEngage2, "engage_2", "Enter Shop / Engage Event", "none"),
            KeyOption(Id::KeyWorldMap, "world_map", "World Map", "The world map.", "left"),
            KeyOption2(Id::KeyWorldMap2, "world_map_2", "World Map", "none"),
            KeyOption(Id::KeySms, "sms", "SMS System", "Your text messages.", "right"),
            KeyOption2(Id::KeySms2, "sms_2", "SMS System", "none"),
            KeyOption(Id::KeyBlacklist, "blacklist", "Blacklist", "The Blacklist.", "down"),
            KeyOption2(Id::KeyBlacklist2, "blacklist_2", "Blacklist", "none"),
            KeyOption(Id::KeyNextSong, "next_song", "Next Song", "Skip to the next EA Trax track.", "z"),
            KeyOption2(Id::KeyNextSong2, "next_song_2", "Next Song", "none"),
            KeyOption(Id::KeySkipCutscene, "skip_cutscene", "Skip Cutscene", "Skip in-game cutscenes and race intros.", "space"),
            KeyOption2(Id::KeySkipCutscene2, "skip_cutscene_2", "Skip Cutscene", "none"),
            // Menu & Shop operations
            KeyOption(Id::KeyMenuUp, "menu_up", "Up", "Move up in menus & lists.", "up"),
            KeyOption2(Id::KeyMenuUp2, "menu_up_2", "Up", "none"),
            KeyOption(Id::KeyMenuDown, "menu_down", "Down", "Move down in menus & lists.", "down"),
            KeyOption2(Id::KeyMenuDown2, "menu_down_2", "Down", "none"),
            KeyOption(Id::KeyMenuLeft, "menu_left", "Left", "Move left or adjust slider in menus.", "left"),
            KeyOption2(Id::KeyMenuLeft2, "menu_left_2", "Left", "a"),
            KeyOption(Id::KeyMenuRight, "menu_right", "Right", "Move right or adjust slider in menus.", "right"),
            KeyOption2(Id::KeyMenuRight2, "menu_right_2", "Right", "d"),
            KeyOption(Id::KeyMenuAccept, "menu_accept", "Accept", "Confirm selection or add to cart in menus & shops.", "space"),
            KeyOption2(Id::KeyMenuAccept2, "menu_accept_2", "Accept", "none"),
            KeyOption(Id::KeyMenuBack, "menu_back", "Back", "Go back or cancel in menus & shops.", "backspace"),
            KeyOption2(Id::KeyMenuBack2, "menu_back_2", "Back", "escape"),
            KeyOption(Id::KeyMenuStart, "menu_start", "Start / Help", "Menu Start action (View Cart in shops, Help, or resume).", "return"),
            KeyOption2(Id::KeyMenuStart2, "menu_start_2", "Start / Help", "none"),
            KeyOption(Id::KeyMenuTabPrev, "menu_tab_prev", "Prev Tab", "Previous category or tab in shops & garages (shown as LT on screen).", "q"),
            KeyOption2(Id::KeyMenuTabPrev2, "menu_tab_prev_2", "Prev Tab", "none"),
            KeyOption(Id::KeyMenuTabNext, "menu_tab_next", "Next Tab", "Next category or tab in shops & garages (shown as RT on screen).", "e"),
            KeyOption2(Id::KeyMenuTabNext2, "menu_tab_next_2", "Next Tab", "none"),
            KeyOption(Id::KeyMenuPrevTab, "menu_prev_tab", "Menu Action (LB)", "Screen-specific toggle or action in menus (shown as LB prompt on screen).", "f"),
            KeyOption2(Id::KeyMenuPrevTab2, "menu_prev_tab_2", "Menu Action (LB)", "none"),
            KeyOption(Id::KeyMenuNextTab, "menu_next_tab", "Showcase / Menu (RB)", "Open Showcase in shops & Car Lot, or RB prompt action in menus.", "r"),
            KeyOption2(Id::KeyMenuNextTab2, "menu_next_tab_2", "Showcase / Menu (RB)", "none"),
            KeyOption(Id::KeyMenuActionX, "menu_action_x", "Menu Action (X)", "Context menu action (Challenge, Sort, Reset, Remove; X prompt on screen).", "left_shift"),
            KeyOption2(Id::KeyMenuActionX2, "menu_action_x_2", "Menu Action (X)", "x"),
            KeyOption(Id::KeyMenuOptionY, "menu_option_y", "Menu Option (Y)", "Secondary menu option (Visuals, Filter, Info, EA Messenger; Y prompt on screen).", "left_ctrl"),
            KeyOption2(Id::KeyMenuOptionY2, "menu_option_y_2", "Menu Option (Y)", "none"),
            KeyOption(Id::KeyMenuTrax, "menu_trax", "EA Trax / L-Stick", "Skip track or L-Stick Click prompt action in menus.", "z"),
            KeyOption2(Id::KeyMenuTrax2, "menu_trax_2", "EA Trax / L-Stick", "none"),
            KeyOption(Id::KeyMenuExtraRS, "menu_extra_rs", "R-Stick Click", "Screen-specific R-Stick Click prompt action in menus.", "c"),
            KeyOption2(Id::KeyMenuExtraRS2, "menu_extra_rs_2", "R-Stick Click", "none"),
            // Garage & Showcase Car Camera
            KeyOption(Id::KeyCarCamUp, "car_cam_up", "Car Camera Up", "Orbit car camera up in shops, garage & Showcase.", "o"),
            KeyOption2(Id::KeyCarCamUp2, "car_cam_up_2", "Car Camera Up", "none"),
            KeyOption(Id::KeyCarCamDown, "car_cam_down", "Car Camera Down", "Orbit car camera down in shops, garage & Showcase.", "l"),
            KeyOption2(Id::KeyCarCamDown2, "car_cam_down_2", "Car Camera Down", "none"),
            KeyOption(Id::KeyCarCamLeft, "car_cam_left", "Car Camera Left", "Orbit car camera left in shops, garage & Showcase.", "k"),
            KeyOption2(Id::KeyCarCamLeft2, "car_cam_left_2", "Car Camera Left", "none"),
            KeyOption(Id::KeyCarCamRight, "car_cam_right", "Car Camera Right", "Orbit car camera right in shops, garage & Showcase.", "semicolon"),
            KeyOption2(Id::KeyCarCamRight2, "car_cam_right_2", "Car Camera Right", "none"),
            // Car Showcase Zoom
            KeyOption(Id::KeyShowcaseZoomIn, "showcase_zoom_in", "Showcase Zoom In", "Zoom in inside Car Showcase (separate from shop tabs).", "w"),
            KeyOption2(Id::KeyShowcaseZoomIn2, "showcase_zoom_in_2", "Showcase Zoom In", "equals"),
            KeyOption(Id::KeyShowcaseZoomOut, "showcase_zoom_out", "Showcase Zoom Out", "Zoom out inside Car Showcase (separate from shop tabs).", "s"),
            KeyOption2(Id::KeyShowcaseZoomOut2, "showcase_zoom_out_2", "Showcase Zoom Out", "minus"),
            // World Map
            KeyOption(Id::KeyMapCursorUp, "map_cursor_up", "Map Cursor Up", "Move cursor up on the World Map.", "up"),
            KeyOption2(Id::KeyMapCursorUp2, "map_cursor_up_2", "Map Cursor Up", "none"),
            KeyOption(Id::KeyMapCursorDown, "map_cursor_down", "Map Cursor Down", "Move cursor down on the World Map.", "down"),
            KeyOption2(Id::KeyMapCursorDown2, "map_cursor_down_2", "Map Cursor Down", "none"),
            KeyOption(Id::KeyMapCursorLeft, "map_cursor_left", "Map Cursor Left", "Move cursor left on the World Map.", "left"),
            KeyOption2(Id::KeyMapCursorLeft2, "map_cursor_left_2", "Map Cursor Left", "none"),
            KeyOption(Id::KeyMapCursorRight, "map_cursor_right", "Map Cursor Right", "Move cursor right on the World Map.", "right"),
            KeyOption2(Id::KeyMapCursorRight2, "map_cursor_right_2", "Map Cursor Right", "none"),
            KeyOption(Id::KeyMapPrevTab, "map_prev_tab", "Map Prev Tab", "Previous category on World Map (Locations / Event).", "q"),
            KeyOption2(Id::KeyMapPrevTab2, "map_prev_tab_2", "Map Prev Tab", "none"),
            KeyOption(Id::KeyMapNextTab, "map_next_tab", "Map Next Tab", "Next category on World Map (Locations / Event).", "e"),
            KeyOption2(Id::KeyMapNextTab2, "map_next_tab_2", "Map Next Tab", "none"),
            KeyOption(Id::KeyMapZoomIn, "map_zoom_in", "Map Zoom In", "Zoom in on the World Map (separate from tabs).", "w"),
            KeyOption2(Id::KeyMapZoomIn2, "map_zoom_in_2", "Map Zoom In", "equals"),
            KeyOption(Id::KeyMapZoomOut, "map_zoom_out", "Map Zoom Out", "Zoom out on the World Map (separate from tabs).", "s"),
            KeyOption2(Id::KeyMapZoomOut2, "map_zoom_out_2", "Map Zoom Out", "minus"),
            KeyOption(Id::KeyMapGps, "map_gps", "Activate GPS", "Set GPS route or jump to highlighted World Map item.", "space"),
            KeyOption2(Id::KeyMapGps2, "map_gps_2", "Activate GPS", "return"),
            KeyOption(Id::KeyMapIcons, "map_icons", "Toggle Icon Visibility", "Open or close the World Map Icon Visibility filter drawer.", "left_shift"),
            KeyOption2(Id::KeyMapIcons2, "map_icons_2", "Toggle Icon Visibility", "x"),
            KeyOption(Id::KeyMapBack, "map_back", "Map Back", "Close the World Map.", "backspace"),
            KeyOption2(Id::KeyMapBack2, "map_back_2", "Map Back", "escape"),
            // Controls > Controller (GitHub #27 for core Driving/HUD actions + optional
            // controller Secondaries and non-#27 Driving/Menus/Car Camera overrides).
            PadOption(Id::PadGas, "accelerate", "Accelerate", "The gas. On a trigger or a stick it goes by how far; on a button, all or nothing.", "NFSMW_PAD_ACCELERATE"),
            PadOption(Id::PadBrake, "brake", "Brake / Reverse", "Brake, and reverse from a stop. On a trigger or a stick it goes by how far; on a button, all or nothing.", "NFSMW_PAD_BRAKE"),
            PadOption(Id::PadEbrake, "ebrake", "E-Brake", "The handbrake.", "NFSMW_PAD_EBRAKE"),
            PadOption(Id::PadNitrous, "nitrous", "Nitrous", "Nitrous boost, while held.", "NFSMW_PAD_NITROUS"),
            PadOption(Id::PadSpeedbreaker, "speedbreaker", "Speedbreaker", "Slows time for a moment.", "NFSMW_PAD_SPEEDBREAKER"),
            PadOption(Id::PadShiftUp, "shift_up", "Shift Up", "A gear up (manual transmission).", "NFSMW_PAD_SHIFT_UP"),
            PadOption(Id::PadShiftDown, "shift_down", "Shift Down", "A gear down (manual transmission).", "NFSMW_PAD_SHIFT_DOWN"),
            PadOption(Id::PadCamera, "camera", "Change Camera", "The next camera view.", "NFSMW_PAD_CAMERA"),
            PadOption(Id::PadLookBack, "look_back", "Look Back", "Looks behind the car while held.", "NFSMW_PAD_LOOK_BACK"),
            PadOption(Id::PadLookBack2, "look_back_2", "Look Back (2nd Button)", "Look Back on a second button, as the game has it.", "NFSMW_PAD_LOOK_BACK_2"),
            PadOption(Id::PadReset, "reset_car", "Reset Car", "Puts the car back on the road.", "NFSMW_PAD_RESET_CAR"),
            PadOption(Id::PadEngage, "engage", "Enter Shop / Engage Event", "Enters the shop or starts the event at hand; in a race, the standings.", "NFSMW_PAD_ENGAGE"),
            PadOption(Id::PadWorldMap, "world_map", "World Map", "The world map.", "NFSMW_PAD_WORLD_MAP"),
            PadOption(Id::PadSms, "sms", "SMS System", "Your text messages.", "NFSMW_PAD_SMS"),
            PadOption(Id::PadBlacklist, "blacklist", "Blacklist", "The Blacklist.", "NFSMW_PAD_BLACKLIST"),
            PadSecondaryOption(Id::PadGas2, "accelerate_2", "Accelerate (Secondary)", "Optional second controller input for Accelerate.", "NFSMW_PAD_ACCELERATE_2"),
            PadSecondaryOption(Id::PadBrake2, "brake_2", "Brake / Reverse (Secondary)", "Optional second controller input for Brake / Reverse.", "NFSMW_PAD_BRAKE_2"),
            PadSecondaryOption(Id::PadEbrake2, "ebrake_2", "E-Brake (Secondary)", "Optional second controller input for E-Brake.", "NFSMW_PAD_EBRAKE_2"),
            PadSecondaryOption(Id::PadNitrous2, "nitrous_2", "Nitrous (Secondary)", "Optional second controller input for Nitrous.", "NFSMW_PAD_NITROUS_2"),
            PadSecondaryOption(Id::PadSpeedbreaker2, "speedbreaker_2", "Speedbreaker (Secondary)", "Optional second controller input for Speedbreaker.", "NFSMW_PAD_SPEEDBREAKER_2"),
            PadSecondaryOption(Id::PadShiftUp2, "shift_up_2", "Shift Up (Secondary)", "Optional second controller input for Shift Up.", "NFSMW_PAD_SHIFT_UP_2"),
            PadSecondaryOption(Id::PadShiftDown2, "shift_down_2", "Shift Down (Secondary)", "Optional second controller input for Shift Down.", "NFSMW_PAD_SHIFT_DOWN_2"),
            PadSecondaryOption(Id::PadCamera2, "camera_2", "Change Camera (Secondary)", "Optional second controller input for Change Camera.", "NFSMW_PAD_CAMERA_2"),
            PadSecondaryOption(Id::PadReset2, "reset_car_2", "Reset Car (Secondary)", "Optional second controller input for Reset Car.", "NFSMW_PAD_RESET_CAR_2"),
            PadSecondaryOption(Id::PadEngage2, "engage_2", "Enter Shop / Engage Event (Secondary)", "Optional second controller input for Enter Shop / Engage Event.", "NFSMW_PAD_ENGAGE_2"),
            PadSecondaryOption(Id::PadWorldMap2, "world_map_2", "World Map (Secondary)", "Optional second controller input for World Map.", "NFSMW_PAD_WORLD_MAP_2"),
            PadSecondaryOption(Id::PadSms2, "sms_2", "SMS System (Secondary)", "Optional second controller input for SMS System.", "NFSMW_PAD_SMS_2"),
            PadSecondaryOption(Id::PadBlacklist2, "blacklist_2", "Blacklist (Secondary)", "Optional second controller input for Blacklist.", "NFSMW_PAD_BLACKLIST_2"),
            PadFullSecondaryOption(Id::PadSteerLeft2, "steer_left_2", "Steer Left (Secondary)", "Optional second controller input for Steer Left.", "NFSMW_PAD_STEER_LEFT_2"),
            PadFullSecondaryOption(Id::PadSteerRight2, "steer_right_2", "Steer Right (Secondary)", "Optional second controller input for Steer Right.", "NFSMW_PAD_STEER_RIGHT_2"),
            PadFullSecondaryOption(Id::PadPause2, "pause_2", "Pause Game (Secondary)", "Optional second controller input for Pause Game.", "NFSMW_PAD_PAUSE_2"),
            PadFullSecondaryOption(Id::PadNextSong2, "next_song_2", "Next Song (Secondary)", "Optional second controller input for Next Song.", "NFSMW_PAD_NEXT_SONG_2"),
            PadFullSecondaryOption(Id::PadSkipCutscene2, "skip_cutscene_2", "Skip Cutscene (Secondary)", "Optional second controller input for Skip Cutscene.", "NFSMW_PAD_SKIP_CUTSCENE_2"),
            PadFullSecondaryOption(Id::PadMenuUp2, "menu_up_2", "Menu Up (Secondary)", "Optional second controller input for Menu Up.", "NFSMW_PAD_MENU_UP_2"),
            PadFullSecondaryOption(Id::PadMenuDown2, "menu_down_2", "Menu Down (Secondary)", "Optional second controller input for Menu Down.", "NFSMW_PAD_MENU_DOWN_2"),
            PadFullSecondaryOption(Id::PadMenuLeft2, "menu_left_2", "Menu Left (Secondary)", "Optional second controller input for Menu Left.", "NFSMW_PAD_MENU_LEFT_2"),
            PadFullSecondaryOption(Id::PadMenuRight2, "menu_right_2", "Menu Right (Secondary)", "Optional second controller input for Menu Right.", "NFSMW_PAD_MENU_RIGHT_2"),
            PadFullSecondaryOption(Id::PadMenuAccept2, "menu_accept_2", "Menu Accept (Secondary)", "Optional second controller input for Menu Accept.", "NFSMW_PAD_MENU_ACCEPT_2"),
            PadFullSecondaryOption(Id::PadMenuBack2, "menu_back_2", "Menu Back (Secondary)", "Optional second controller input for Menu Back.", "NFSMW_PAD_MENU_BACK_2"),
            PadFullSecondaryOption(Id::PadMenuStart2, "menu_start_2", "Menu Start (Secondary)", "Optional second controller input for Menu Start.", "NFSMW_PAD_MENU_START_2"),
            PadFullSecondaryOption(Id::PadMenuTabPrev2, "menu_tab_prev_2", "Prev Tab (Secondary)", "Optional second controller input for Prev Tab.", "NFSMW_PAD_MENU_TAB_PREV_2"),
            PadFullSecondaryOption(Id::PadMenuTabNext2, "menu_tab_next_2", "Next Tab (Secondary)", "Optional second controller input for Next Tab.", "NFSMW_PAD_MENU_TAB_NEXT_2"),
            PadFullSecondaryOption(Id::PadMenuPrevTab2, "menu_prev_tab_2", "Menu Action LB (Secondary)", "Optional second controller input for Menu Action (LB prompt).", "NFSMW_PAD_MENU_PREV_TAB_2"),
            PadFullSecondaryOption(Id::PadMenuNextTab2, "menu_next_tab_2", "Showcase / Menu RB (Secondary)", "Optional second controller input for Showcase / Menu (RB prompt).", "NFSMW_PAD_MENU_NEXT_TAB_2"),
            PadFullSecondaryOption(Id::PadMenuActionX2, "menu_action_x_2", "Menu X / Action (Secondary)", "Optional second controller input for Menu X / Action.", "NFSMW_PAD_MENU_ACTION_X_2"),
            PadFullSecondaryOption(Id::PadMenuOptionY2, "menu_option_y_2", "Menu Y / Options (Secondary)", "Optional second controller input for Menu Y / Options.", "NFSMW_PAD_MENU_OPTION_Y_2"),
            PadFullSecondaryOption(Id::PadMenuTrax2, "menu_trax_2", "EA Trax / L-Stick (Secondary)", "Optional second controller input for EA Trax / L-Stick.", "NFSMW_PAD_MENU_TRAX_2"),
            PadFullSecondaryOption(Id::PadMenuExtraRS2, "menu_extra_rs_2", "R-Stick Click (Secondary)", "Optional second controller input for R-Stick Click.", "NFSMW_PAD_MENU_EXTRA_RS_2"),
            PadFullSecondaryOption(Id::PadCarCamUp2, "car_cam_up_2", "Car Camera Up (Secondary)", "Optional second controller input for Car Camera Up.", "NFSMW_PAD_CAR_CAM_UP_2"),
            PadFullSecondaryOption(Id::PadCarCamDown2, "car_cam_down_2", "Car Camera Down (Secondary)", "Optional second controller input for Car Camera Down.", "NFSMW_PAD_CAR_CAM_DOWN_2"),
            PadFullSecondaryOption(Id::PadCarCamLeft2, "car_cam_left_2", "Car Camera Left (Secondary)", "Optional second controller input for Car Camera Left.", "NFSMW_PAD_CAR_CAM_LEFT_2"),
            PadFullSecondaryOption(Id::PadCarCamRight2, "car_cam_right_2", "Car Camera Right (Secondary)", "Optional second controller input for Car Camera Right.", "NFSMW_PAD_CAR_CAM_RIGHT_2"),
            PadFullSecondaryOption(Id::PadShowcaseZoomIn2, "showcase_zoom_in_2", "Showcase Zoom In (Secondary)", "Optional second controller input for Showcase Zoom In.", "NFSMW_PAD_SHOWCASE_ZOOM_IN_2"),
            PadFullSecondaryOption(Id::PadShowcaseZoomOut2, "showcase_zoom_out_2", "Showcase Zoom Out (Secondary)", "Optional second controller input for Showcase Zoom Out.", "NFSMW_PAD_SHOWCASE_ZOOM_OUT_2"),
            PadFullSecondaryOption(Id::PadMapCursorUp2, "map_cursor_up_2", "Map Cursor Up (Secondary)", "Optional second controller input for Map Cursor Up.", "NFSMW_PAD_MAP_CURSOR_UP_2"),
            PadFullSecondaryOption(Id::PadMapCursorDown2, "map_cursor_down_2", "Map Cursor Down (Secondary)", "Optional second controller input for Map Cursor Down.", "NFSMW_PAD_MAP_CURSOR_DOWN_2"),
            PadFullSecondaryOption(Id::PadMapCursorLeft2, "map_cursor_left_2", "Map Cursor Left (Secondary)", "Optional second controller input for Map Cursor Left.", "NFSMW_PAD_MAP_CURSOR_LEFT_2"),
            PadFullSecondaryOption(Id::PadMapCursorRight2, "map_cursor_right_2", "Map Cursor Right (Secondary)", "Optional second controller input for Map Cursor Right.", "NFSMW_PAD_MAP_CURSOR_RIGHT_2"),
            PadFullSecondaryOption(Id::PadMapPrevTab2, "map_prev_tab_2", "Map Prev Tab (Secondary)", "Optional second controller input for Map Prev Tab.", "NFSMW_PAD_MAP_PREV_TAB_2"),
            PadFullSecondaryOption(Id::PadMapNextTab2, "map_next_tab_2", "Map Next Tab (Secondary)", "Optional second controller input for Map Next Tab.", "NFSMW_PAD_MAP_NEXT_TAB_2"),
            PadFullSecondaryOption(Id::PadMapZoomIn2, "map_zoom_in_2", "Map Zoom In (Secondary)", "Optional second controller input for Map Zoom In.", "NFSMW_PAD_MAP_ZOOM_IN_2"),
            PadFullSecondaryOption(Id::PadMapZoomOut2, "map_zoom_out_2", "Map Zoom Out (Secondary)", "Optional second controller input for Map Zoom Out.", "NFSMW_PAD_MAP_ZOOM_OUT_2"),
            PadFullSecondaryOption(Id::PadMapGps2, "map_gps_2", "Activate GPS (Secondary)", "Optional second controller input for Activate GPS.", "NFSMW_PAD_MAP_GPS_2"),
            PadFullSecondaryOption(Id::PadMapIcons2, "map_icons_2", "Toggle Icon Visibility (Secondary)", "Optional second controller input for Toggle Icon Visibility.", "NFSMW_PAD_MAP_ICONS_2"),
            PadFullSecondaryOption(Id::PadMapBack2, "map_back_2", "Map Back (Secondary)", "Optional second controller input for Map Back.", "NFSMW_PAD_MAP_BACK_2"),
            PadFullPrimaryOption(Id::PadSteerLeft, "steer_left", "Steer Left (Primary)", "Primary controller input override for Steer Left.", "NFSMW_PAD_STEER_LEFT"),
            PadFullPrimaryOption(Id::PadSteerRight, "steer_right", "Steer Right (Primary)", "Primary controller input override for Steer Right.", "NFSMW_PAD_STEER_RIGHT"),
            PadFullPrimaryOption(Id::PadPause, "pause", "Pause Game (Primary)", "Primary controller input override for Pause Game.", "NFSMW_PAD_PAUSE"),
            PadFullPrimaryOption(Id::PadNextSong, "next_song", "Next Song (Primary)", "Primary controller input override for Next Song.", "NFSMW_PAD_NEXT_SONG"),
            PadFullPrimaryOption(Id::PadSkipCutscene, "skip_cutscene", "Skip Cutscene (Primary)", "Primary controller input override for Skip Cutscene.", "NFSMW_PAD_SKIP_CUTSCENE"),
            PadFullPrimaryOption(Id::PadMenuUp, "menu_up", "Menu Up (Primary)", "Primary controller input override for Menu Up.", "NFSMW_PAD_MENU_UP"),
            PadFullPrimaryOption(Id::PadMenuDown, "menu_down", "Menu Down (Primary)", "Primary controller input override for Menu Down.", "NFSMW_PAD_MENU_DOWN"),
            PadFullPrimaryOption(Id::PadMenuLeft, "menu_left", "Menu Left (Primary)", "Primary controller input override for Menu Left.", "NFSMW_PAD_MENU_LEFT"),
            PadFullPrimaryOption(Id::PadMenuRight, "menu_right", "Menu Right (Primary)", "Primary controller input override for Menu Right.", "NFSMW_PAD_MENU_RIGHT"),
            PadFullPrimaryOption(Id::PadMenuAccept, "menu_accept", "Menu Accept (Primary)", "Primary controller input override for Menu Accept.", "NFSMW_PAD_MENU_ACCEPT"),
            PadFullPrimaryOption(Id::PadMenuBack, "menu_back", "Menu Back (Primary)", "Primary controller input override for Menu Back.", "NFSMW_PAD_MENU_BACK"),
            PadFullPrimaryOption(Id::PadMenuStart, "menu_start", "Menu Start (Primary)", "Primary controller input override for Menu Start.", "NFSMW_PAD_MENU_START"),
            PadFullPrimaryOption(Id::PadMenuTabPrev, "menu_tab_prev", "Prev Tab (Primary)", "Primary controller input override for Prev Tab.", "NFSMW_PAD_MENU_TAB_PREV"),
            PadFullPrimaryOption(Id::PadMenuTabNext, "menu_tab_next", "Next Tab (Primary)", "Primary controller input override for Next Tab.", "NFSMW_PAD_MENU_TAB_NEXT"),
            PadFullPrimaryOption(Id::PadMenuPrevTab, "menu_prev_tab", "Menu Action LB (Primary)", "Primary controller input override for Menu Action (LB prompt).", "NFSMW_PAD_MENU_PREV_TAB"),
            PadFullPrimaryOption(Id::PadMenuNextTab, "menu_next_tab", "Showcase / Menu RB (Primary)", "Primary controller input override for Showcase / Menu (RB prompt).", "NFSMW_PAD_MENU_NEXT_TAB"),
            PadFullPrimaryOption(Id::PadMenuActionX, "menu_action_x", "Menu X / Action (Primary)", "Primary controller input override for Menu X / Action.", "NFSMW_PAD_MENU_ACTION_X"),
            PadFullPrimaryOption(Id::PadMenuOptionY, "menu_option_y", "Menu Y / Options (Primary)", "Primary controller input override for Menu Y / Options.", "NFSMW_PAD_MENU_OPTION_Y"),
            PadFullPrimaryOption(Id::PadMenuTrax, "menu_trax", "EA Trax / L-Stick (Primary)", "Primary controller input override for EA Trax / L-Stick.", "NFSMW_PAD_MENU_TRAX"),
            PadFullPrimaryOption(Id::PadMenuExtraRS, "menu_extra_rs", "R-Stick Click (Primary)", "Primary controller input override for R-Stick Click.", "NFSMW_PAD_MENU_EXTRA_RS"),
            PadFullPrimaryOption(Id::PadCarCamUp, "car_cam_up", "Car Camera Up (Primary)", "Primary controller input override for Car Camera Up.", "NFSMW_PAD_CAR_CAM_UP"),
            PadFullPrimaryOption(Id::PadCarCamDown, "car_cam_down", "Car Camera Down (Primary)", "Primary controller input override for Car Camera Down.", "NFSMW_PAD_CAR_CAM_DOWN"),
            PadFullPrimaryOption(Id::PadCarCamLeft, "car_cam_left", "Car Camera Left (Primary)", "Primary controller input override for Car Camera Left.", "NFSMW_PAD_CAR_CAM_LEFT"),
            PadFullPrimaryOption(Id::PadCarCamRight, "car_cam_right", "Car Camera Right (Primary)", "Primary controller input override for Car Camera Right.", "NFSMW_PAD_CAR_CAM_RIGHT"),
            PadFullPrimaryOption(Id::PadShowcaseZoomIn, "showcase_zoom_in", "Showcase Zoom In (Primary)", "Primary controller input override for Showcase Zoom In.", "NFSMW_PAD_SHOWCASE_ZOOM_IN"),
            PadFullPrimaryOption(Id::PadShowcaseZoomOut, "showcase_zoom_out", "Showcase Zoom Out (Primary)", "Primary controller input override for Showcase Zoom Out.", "NFSMW_PAD_SHOWCASE_ZOOM_OUT"),
            PadFullPrimaryOption(Id::PadMapCursorUp, "map_cursor_up", "Map Cursor Up (Primary)", "Primary controller input override for Map Cursor Up.", "NFSMW_PAD_MAP_CURSOR_UP"),
            PadFullPrimaryOption(Id::PadMapCursorDown, "map_cursor_down", "Map Cursor Down (Primary)", "Primary controller input override for Map Cursor Down.", "NFSMW_PAD_MAP_CURSOR_DOWN"),
            PadFullPrimaryOption(Id::PadMapCursorLeft, "map_cursor_left", "Map Cursor Left (Primary)", "Primary controller input override for Map Cursor Left.", "NFSMW_PAD_MAP_CURSOR_LEFT"),
            PadFullPrimaryOption(Id::PadMapCursorRight, "map_cursor_right", "Map Cursor Right (Primary)", "Primary controller input override for Map Cursor Right.", "NFSMW_PAD_MAP_CURSOR_RIGHT"),
            PadFullPrimaryOption(Id::PadMapPrevTab, "map_prev_tab", "Map Prev Tab (Primary)", "Primary controller input override for Map Prev Tab.", "NFSMW_PAD_MAP_PREV_TAB"),
            PadFullPrimaryOption(Id::PadMapNextTab, "map_next_tab", "Map Next Tab (Primary)", "Primary controller input override for Map Next Tab.", "NFSMW_PAD_MAP_NEXT_TAB"),
            PadFullPrimaryOption(Id::PadMapZoomIn, "map_zoom_in", "Map Zoom In (Primary)", "Primary controller input override for Map Zoom In.", "NFSMW_PAD_MAP_ZOOM_IN"),
            PadFullPrimaryOption(Id::PadMapZoomOut, "map_zoom_out", "Map Zoom Out (Primary)", "Primary controller input override for Map Zoom Out.", "NFSMW_PAD_MAP_ZOOM_OUT"),
            PadFullPrimaryOption(Id::PadMapGps, "map_gps", "Activate GPS (Primary)", "Primary controller input override for Activate GPS.", "NFSMW_PAD_MAP_GPS"),
            PadFullPrimaryOption(Id::PadMapIcons, "map_icons", "Toggle Icon Visibility (Primary)", "Primary controller input override for Toggle Icon Visibility.", "NFSMW_PAD_MAP_ICONS"),
            PadFullPrimaryOption(Id::PadMapBack, "map_back", "Map Back (Primary)", "Primary controller input override for Map Back.", "NFSMW_PAD_MAP_BACK"),
            // Fixes
            { .id = Id::FixTimebug, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Restart,
              .table = "fixes", .key = "fix_timebug", .label = "Fix Timebug",
              .description = "The original gameplay timer drifts as its clock loses floating-point precision over time. After 5 hours of gameplay, it runs about 5% faster; after 9 hours, it runs about 6% slower.",
              .env = "NFSMW_FIX_TIMEBUG", .defaultValue = 0 },
            { .id = Id::FixStuckWeather, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "fix_stuck_weather", .label = "Fix Stuck Weather",
              .description = "The original game lets cutscenes (NIS) override the weather and rarely clears it, so it becomes stuck until you restart the whole game. The bugfix clears it on safehouse visits.",
              .env = "NFSMW_FIX_STUCK_WEATHER", .defaultValue = 0 },
            { .id = Id::FixBustedScenes, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "fix_busted_scenes", .label = "Fix Busted Scenes",
              .description = "The original game plays the busted scenes (NIS) of heat levels 4+ instead of the ones intended for heat levels 2 and 3 due to a missing break in a switch case.",
              .env = "NFSMW_FIX_BUSTED_SCENES", .defaultValue = 0 },
            { .id = Id::FixLeaderboardRefresh, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "fix_leaderboard_refresh", .label = "Fix Leaderboard Refresh",
              .description = "The race leaderboard switches between names and gaps twice as fast on 60 FPS compared to 30 FPS. The bugfix makes it switch every 3.1 seconds, like on 30 FPS, regardless of framerate.",
              .env = "NFSMW_FIX_LEADERBOARD", .defaultValue = 0 },
            { .id = Id::FixCopSpoilerDamage, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Restart,
              .table = "fixes", .key = "fix_cop_spoiler_damage", .label = "Fix Cop Spoiler Damage",
              .description = "The original game never shows damage on the spoilers of the Sgt. Cross Corvette and the unmarked cop Corvettes due to the spoiler missing from the car damage zone map.",
              .env = "NFSMW_FIX_COP_SPOILER", .defaultValue = 0 },
            { .id = Id::FixPursuitCrashes, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "fix_pursuit_crashes", .label = "Fix Pursuit Crashes",
              .description = "The original game can crash in pursuit due to roadblock calling a cop car destroyed after its request, and a listener loop running past the end of its list when a pursuit HUD part leaves it mid-loop.",
              .env = "NFSMW_FIX_PURSUIT_CRASHES", .defaultValue = 0 },
            { .id = Id::FixSpeedCameraSigns, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Restart,
              .table = "fixes", .key = "fix_speed_camera_signs", .label = "Fix Speed Camera Signs",
              .description = "Two of the milestones' speed camera signs (Blacklist #7 and #8) can't be seen: the original game puts one under the road and one above a tunnel's ceiling. The bugfix puts both on the road.",
              .env = "NFSMW_FIX_SPEED_CAMERA_SIGNS", .defaultValue = 0 },
            { .id = Id::FixBusDepotGlass, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "fix_bus_depot_glass", .label = "Fix Bus Depot Glass",
              .description = "The glass of Rosewood's bus depot no longer glares white from inside: you see through it, as through dark glass. The original game glares too.",
              .env = "NFSMW_FIX_BUS_DEPOT_GLASS", .defaultValue = 1 },  // on: the glare is taken for a bug by every player who wrote (project(u), 2027-01-01)
            { .id = Id::IntroVideos, .category = Category::Fixes, .type = Type::Enum, .apply = Apply::Restart,
              .table = "fixes", .key = "intro_videos", .label = "Intro Videos",
              .description = "Choose which intro videos to play on start.",
              .env = "NFSMW_FIX_INTRO_VIDEOS", .defaultValue = double(int32_t(IntroVideos::Original)), .entries = kIntroVideosEntries },
            { .id = Id::InGameTraxSkip, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "in_game_trax_skip", .label = "Skip EA Trax™ In-Game",
              .description = "The original game skips only in menus. On: in a race, Enter Shop / Engage Event skips songs and Blacklist shows standings; Driving & HUD > Next Song skips in free roam and races (free roam Engage / Blacklist stays unchanged).",
              .env = "NFSMW_FIX_TRAX_SKIP", .defaultValue = 0 },
            { .id = Id::PercentComplete1Lap, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "percent_complete_1_lap_races", .label = "Percent Complete in 1-Lap Races",
              .description = "A one-lap circuit race shows LAP 1/1 all the way round. On: the COMPLETE % meter the game shows in Sprint races instead. Races of two or more laps keep the lap counter.",
              .env = "NFSMW_FIX_RACE_PROGRESS", .defaultValue = 0 },
            { .id = Id::MainMenuQuit, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Restart, .hidden = !ui::quit::kOffered,
              .table = "fixes", .key = "main_menu_quit", .label = "Main Menu Quit",
              .description = "The original console UI doesn't let you quit. On: quit with Menus & Shops > Back on the top-level main menu, as in the PC version. Hidden and disabled on iPhone / iPad.",
              .env = "NFSMW_FIX_MAIN_MENU_QUIT", .defaultValue = 0 },
            { .id = Id::HideXboxLiveEntry, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "hide_xbox_live_entry", .label = "Hide Xbox Live Entry",
              .description = "Online multiplayer is no longer usable, so you may choose to hide the corresponding menu entry.",
              .env = "NFSMW_FIX_XBOX_LIVE", .defaultValue = 0 },
            { .id = Id::HideEsrbDisclaimer, .category = Category::Fixes, .type = Type::Bool, .apply = Apply::Live,
              .table = "fixes", .key = "hide_esrb_disclaimer", .label = "Hide ESRB Disclaimer",
              .description = "Online play notice on the splash screen. USA release only; already hidden on other releases.",
              .env = "NFSMW_FIX_ESRB", .defaultValue = 0 },
            { .id = Id::MirrorInChaseCams, .category = Category::Fixes, .type = Type::Enum, .apply = Apply::Live,
              .table = "fixes", .key = "mirror_in_chase_cams", .label = "Mirror in Chase Cams",
              .description = "Shown: the rear-view mirror in every camera, as on the Xbox 360. Hidden: no mirror in the two chase cameras; the bumper and hood cameras keep it.",
              .env = "NFSMW_FIX_MIRROR_CHASE_CAMS", .defaultValue = double(int32_t(MirrorInChaseCams::Shown)), .entries = kMirrorInChaseCamsEntries },
            { .id = Id::TipsOnLoadscreens, .category = Category::Fixes, .type = Type::Enum, .apply = Apply::Live,
              .table = "fixes", .key = "tips_on_loadscreens", .label = "Tips on Loading Screens",
              .description = "Loading screens may show a game tip or the gamepad layout. Useful on a real console but can be a nuisance here, since they usually pass by too fast to read. You may choose to hide them.",
              .env = "NFSMW_FIX_LOADING_TIPS", .defaultValue = double(int32_t(TipsOnLoadscreens::Shown)), .entries = kTipsOnLoadscreensEntries },
            { .id = Id::Subtitles, .category = Category::Fixes, .type = Type::Enum, .apply = Apply::Live,
              .table = "fixes", .key = "subtitles", .label = "Subtitles",
              .description = "The game automatically shows story movie subtitles only when the game locale differs from the voiceover language. You can choose to force them on or off regardless. No story movie subtitles exist for French, Italian, German and Spanish locales, so no option will show them.",
              .env = "NFSMW_FIX_SUBTITLES", .defaultValue = double(int32_t(Subtitles::Auto)), .entries = kSubtitlesEntries },
            // Mods
            { .id = Id::GamepadPrompts, .category = Category::Mods, .type = Type::Enum,
              .apply = Apply::Restart, .table = "mods", .key = "gamepad_prompts",
              .label = "Gamepad Prompts",
              .description = "HD button icons: a redrawn Xbox 360 set, Xbox One, PlayStation 3 and 4, Nintendo Switch.",
              .env = "NFSMW_MOD_GAMEPAD_PROMPTS",
              .defaultValue = double(int32_t(GamepadPrompts::Original)),
              .entries = kGamepadPromptsEntries },
            { .id = Id::HdHudMod, .category = Category::Mods, .type = Type::Bool,
              .apply = Apply::Restart, .table = "mods", .key = "hd_hud_mod",
              .label = "HD HUD Mod",
              .description = "Sharper HUD, menu and font textures, redrawn at up to 4K. Uses up to 50 MB of memory.",
              .env = "NFSMW_MOD_HD_HUD", .defaultValue = 0 },
            // Advanced
            { .id = Id::AsyncShaders, .category = Category::Advanced, .type = Type::Bool, .apply = Apply::Live,
              .table = "advanced", .key = "async_shaders", .label = "Asynchronous Shaders",
              .description = "Skip an object for a frame or two while its shader compiles, instead of stuttering.",
              .env = "NFSMW_ASYNC_PIPELINES", .defaultValue = 1 },
            { .id = Id::PerformanceOverlay, .category = Category::Advanced, .type = Type::Bool, .apply = Apply::Live,
              .table = "advanced", .key = "performance_overlay", .label = "Performance Overlay",
              .description = "Show the frame rate and frame time in a corner of the screen.",
              .env = "NFSMW_PERF_OVERLAY", .defaultValue = 0 },
            { .id = Id::UpdateCheck, .category = Category::Advanced, .type = Type::Bool, .apply = Apply::Live,
              .table = "advanced", .key = "check_for_updates_at_startup", .label = "Check for Updates at Startup",
              .description = "Ask GitHub once at each launch whether a newer SpeedBreaker is out. Only the question goes out: nothing about you or this device. Off: only Check for Updates asks.",
              .env = "NFSMW_UPDATE_CHECK", .defaultValue = 1 },
            // Game
            { .id = Id::GameLanguage, .category = Category::Game, .type = Type::Enum, .apply = Apply::Restart, .hidden = kLanguageHidden,
              .table = "game", .key = "language", .label = "Language",
              .description = "The language of the game's menus and race text: English (the USA disc's), or French, German, Italian, Spanish, Dutch, Swedish, Danish, Polish or Finnish, from the same disc's files. The movies and the speech stay in English, as the disc has them. The European (PAL) Spanish disc has Spanish movies and speech, and starts in Spanish; another language there keeps them in Spanish.",
              .env = "NFSMW_LANGUAGE", .defaultValue = double(game::language::kEnglish), .entries = kLanguageEntries },
            // Black Edition (GitHub #100): the game's own flag, set once
            // before any of its code runs (game/black_edition.h), so a change
            // waits for the next launch.
            { .id = Id::BlackEdition, .category = Category::Game, .type = Type::Bool, .apply = Apply::Restart,
              .table = "game", .key = "black_edition", .label = "Black Edition",
              .description = "The Black Edition's extra content, which the original disc already holds: ten more bonus cars, a circuit and two sprints in Quick Race, and the Black Edition Challenge in the Challenge Series. A save made with it on still loads with it off; that content is hidden again.",
              .env = "NFSMW_BLACK_EDITION", .defaultValue = 0 },
            // The AI's catch-up (game/catch_up.cpp): the rubber band. The game
            // picks a weight from { 0, 0.5, 1 } for each opponent, and the
            // weight says how far along the blend between two curve sets that
            // opponent sits, lifting a car that falls behind and holding back
            // one that leads; this keeps the middle row and scales the
            // deviations from it. Two choices: 100%, the game as it is, and
            // 50%, the catch-up the race applies at half (a file or the
            // environment may still hold anything from 0.5 to 1: 0 is in the
            // formula but is not offered, and was never raced).
            { .id = Id::CatchUp, .category = Category::Game, .type = Type::Float, .apply = Apply::Live,
              .table = "game", .key = "catch_up", .label = "Catch Up",
              .description = "How much the AI catches up. 100% is the game's own; 50% weakens it.",
              .env = "NFSMW_CATCHUP", .defaultValue = 1.0, .min = 0.5, .max = 1.0, .step = 0.5, .unit = "%" },
            // Achievements (game/achievements.h)
            { .id = Id::AchievementNotifications, .category = Category::Achievements, .type = Type::Bool, .apply = Apply::Live,
              .table = "achievements", .key = "notifications", .label = "Notifications",
              .description = "Show a notification when you earn an achievement. Turning this off keeps your progress.",
              .env = "NFSMW_ACHIEVEMENT_NOTIFICATIONS", .defaultValue = 1 },
            { .id = Id::AchievementSound, .category = Category::Achievements, .type = Type::Bool, .apply = Apply::Live,
              .table = "achievements", .key = "sound", .label = "Notification Sound",
              .description = "Play a soft chime when an achievement notification opens and closes. It follows Master Volume.",
              .env = "NFSMW_ACHIEVEMENT_SOUND", .defaultValue = 1 },
        };
        static_assert(std::size(kOptions) == kCount, "one row per settings::Id");

        consteval bool TableIsConsistent()
        {
            for (size_t i = 0; i < kCount; i++)
            {
                const Option& o = kOptions[i];
                if (size_t(o.id) != i)
                    return false;  // rows in Id order
                // A table's keys are contiguous, so Save writes each table once.
                if (i > 0 && std::string_view(kOptions[i - 1].table) != o.table)
                    for (size_t j = 0; j < i; j++)
                        if (std::string_view(kOptions[j].table) == o.table)
                            return false;
                bool numeric = o.type == Type::Int || o.type == Type::Float;
                if (numeric && !(o.min < o.max && o.step > 0 && o.defaultValue >= o.min && o.defaultValue <= o.max))
                    return false;
                if (o.type == Type::Bool && o.defaultValue != 0 && o.defaultValue != 1)
                    return false;
                if (o.type == Type::Enum)
                {
                    bool found = false;
                    for (const EnumEntry& e : o.entries)
                        found |= double(e.value) == o.defaultValue;
                    if (!found)
                        return false;
                }
                if (o.type == Type::Key && !(KeyCode(o.defaultValue) != keynames::kUnknown && o.min == 0 && o.max == 0 &&
                                             o.step == 0 && o.entries.empty() && !o.hidden))
                    return false;
                if ((o.env == nullptr) != (o.type == Type::Key) || o.label == nullptr || o.description == nullptr)
                    return false;
            }
            return true;
        }
        static_assert(TableIsConsistent());

        // MenuOrder(): these head their page, in this order; every other
        // row keeps its place in Id order.
        constexpr Id kPageFirst[] = { Id::InternalResolution };

        consteval std::array<Id, kCount> MakeMenuOrder()
        {
            std::array<Id, kCount> order{};
            bool placed[kCount]{};
            size_t n = 0;
            for (size_t i = 0; i < kCount; i++)
            {
                // At a page's first row in Id order, the rows that head the
                // page go first.
                for (Id first : kPageFirst)
                    if (!placed[size_t(first)] && kOptions[size_t(first)].category == kOptions[i].category)
                    {
                        order[n++] = first;
                        placed[size_t(first)] = true;
                    }
                if (!placed[i])
                {
                    order[n++] = Id(i);
                    placed[i] = true;
                }
            }
            return order;
        }
        constexpr std::array<Id, kCount> kMenuOrder = MakeMenuOrder();

        // Writers (Set, Load, the first early read) hold s_mutex; the values
        // themselves are atomics, so readers never lock.
        std::mutex s_mutex;
        std::atomic<double> s_stored[kCount]{};    // what settings.toml holds / the menu set
        std::atomic<double> s_envValue[kCount]{};  // this run's environment override
        std::atomic<bool> s_envSet[kCount]{};
        std::atomic<bool> s_modWaiting[kCount]{};  // set by SetModWaiting
        double s_baseline[kCount]{};               // stored values as last loaded or saved (Dirty)
        std::atomic<double> s_deviceDefault[kCount]{};  // SetDeviceDefault's, where s_hasDeviceDefault
        std::atomic<bool> s_hasDeviceDefault[kCount]{};
        bool s_inFile[kCount]{};                   // settings.toml holds it (the last Load read it, or a Save wrote it)
        bool s_frozen = false;                     // Restart options hold their launch values (first Load)
        std::mutex s_saveMutex;                    // whole saves, so the last snapshot is the last file

        constexpr size_t kKeySlotFirst = size_t(Id::KeyAccelerate);
        constexpr size_t kKeySlotCount = size_t(Id::KeyMapBack2) - kKeySlotFirst + 1;
        static_assert(kKeySlotCount == game::keys::kOperations * 2, "Key options contiguous");
        constexpr size_t kLegacyPadKeyCount = hid::keymap::kControls * 2;
        bool s_legacyKeysCarried = false;
        std::atomic<bool> s_legacyPending{ false };
        std::atomic<bool> s_legacyTypeKnown{ false };
        std::atomic<int> s_legacyControlType{ 1 };
        std::array<std::optional<double>, kLegacyPadKeyCount> s_legacyValues{};
        std::array<bool, kKeySlotCount> s_legacyExplicitKeys{};

        // Legacy v0.2.8 [keys] entries (24 Xbox 360 control pairs) carried over
        // once to the matching operations when loading an older settings.toml,
        // indexed by PadInput (0..23) and slot (primary / secondary).
        struct LegacyPadKey
        {
            const char* legacyKey;
            game::keys::PadInput pad;
            bool secondary;
        };
        constexpr LegacyPadKey kLegacyKeys[kLegacyPadKeyCount] = {
            { "right_trigger", game::keys::PadInput::RightTrigger, false },
            { "right_trigger_2", game::keys::PadInput::RightTrigger, true },
            { "left_trigger", game::keys::PadInput::LeftTrigger, false },
            { "left_trigger_2", game::keys::PadInput::LeftTrigger, true },
            { "left_stick_left", game::keys::PadInput::LeftStickLeft, false },
            { "left_stick_left_2", game::keys::PadInput::LeftStickLeft, true },
            { "left_stick_right", game::keys::PadInput::LeftStickRight, false },
            { "left_stick_right_2", game::keys::PadInput::LeftStickRight, true },
            { "left_stick_up", game::keys::PadInput::LeftStickUp, false },
            { "left_stick_up_2", game::keys::PadInput::LeftStickUp, true },
            { "left_stick_down", game::keys::PadInput::LeftStickDown, false },
            { "left_stick_down_2", game::keys::PadInput::LeftStickDown, true },
            { "a", game::keys::PadInput::A, false },
            { "a_2", game::keys::PadInput::A, true },
            { "b", game::keys::PadInput::B, false },
            { "b_2", game::keys::PadInput::B, true },
            { "x", game::keys::PadInput::X, false },
            { "x_2", game::keys::PadInput::X, true },
            { "y", game::keys::PadInput::Y, false },
            { "y_2", game::keys::PadInput::Y, true },
            { "lb", game::keys::PadInput::LB, false },
            { "lb_2", game::keys::PadInput::LB, true },
            { "rb", game::keys::PadInput::RB, false },
            { "rb_2", game::keys::PadInput::RB, true },
            { "dpad_up", game::keys::PadInput::DpadUp, false },
            { "dpad_up_2", game::keys::PadInput::DpadUp, true },
            { "dpad_down", game::keys::PadInput::DpadDown, false },
            { "dpad_down_2", game::keys::PadInput::DpadDown, true },
            { "dpad_left", game::keys::PadInput::DpadLeft, false },
            { "dpad_left_2", game::keys::PadInput::DpadLeft, true },
            { "dpad_right", game::keys::PadInput::DpadRight, false },
            { "dpad_right_2", game::keys::PadInput::DpadRight, true },
            { "start", game::keys::PadInput::Start, false },
            { "start_2", game::keys::PadInput::Start, true },
            { "back", game::keys::PadInput::Back, false },
            { "back_2", game::keys::PadInput::Back, true },
            { "right_stick_up", game::keys::PadInput::RightStickUp, false },
            { "right_stick_up_2", game::keys::PadInput::RightStickUp, true },
            { "right_stick_down", game::keys::PadInput::RightStickDown, false },
            { "right_stick_down_2", game::keys::PadInput::RightStickDown, true },
            { "right_stick_left", game::keys::PadInput::RightStickLeft, false },
            { "right_stick_left_2", game::keys::PadInput::RightStickLeft, true },
            { "right_stick_right", game::keys::PadInput::RightStickRight, false },
            { "right_stick_right_2", game::keys::PadInput::RightStickRight, true },
            { "left_stick_click", game::keys::PadInput::LeftStickClick, false },
            { "left_stick_click_2", game::keys::PadInput::LeftStickClick, true },
            { "right_stick_click", game::keys::PadInput::RightStickClick, false },
            { "right_stick_click_2", game::keys::PadInput::RightStickClick, true },
        };

        int LegacyKeyIndex(std::string_view key)
        {
            for (const LegacyPadKey& k : kLegacyKeys)
                if (key == k.legacyKey)
                    return int(size_t(k.pad) * 2 + (k.secondary ? 1 : 0));
            return -1;
        }

        void ApplyLegacyKeys(int controlType,
            const std::array<std::optional<double>, kLegacyPadKeyCount>& legacyValues,
            const std::array<bool, kKeySlotCount>& explicitKeys,
            std::array<std::optional<double>, kCount>& target);

        // Option i's default on this device (DefaultValue).
        double Default(size_t i)
        {
            return s_hasDeviceDefault[i].load(std::memory_order_acquire) ? s_deviceDefault[i].load(std::memory_order_relaxed)
                                                                          : kOptions[i].defaultValue;
        }

        std::string& LastErrorText()
        {
            static std::string text;  // under s_mutex; LastError()
            return text;
        }

        std::filesystem::path& LoadedPath()
        {
            static std::filesystem::path path;  // under s_mutex
            return path;
        }

        // The [app] table: the game's own records, not options (the menu
        // never shows them). last_version: the version that ran last
        // (user/version_check.h). Under s_mutex.
        constexpr const char* kAppTable = "app";
        constexpr const char* kLastVersionKey = "last_version";
        std::string& LastVersionText()
        {
            static std::string text;
            return text;
        }
        bool s_fileFound = false;  // the last Load found a settings.toml
        bool s_fileLoaded = false; // ...and read and parsed it

        // refresh_notices: the display rates (whole Hz) the refresh-rate
        // notice was closed for (video/refresh_notice.h), "90,144".
        constexpr const char* kRefreshNoticesKey = "refresh_notices";
        std::vector<int>& RefreshNoticesList()
        {
            static std::vector<int> list;
            return list;
        }

        // xbox_usb_rumble_note: the "no rumble over USB" note for an Xbox
        // controller on a Mac (hid/rumble_note.h) was closed.
        constexpr const char* kRumbleNoteKey = "xbox_usb_rumble_note";
        std::atomic<bool> s_rumbleNoteShown{ false };

        // menu_hint: the hint for opening the settings (ui/menu_hint.h) was
        // closed, or the settings were opened: it isn't shown (again).
        constexpr const char* kMenuHintKey = "menu_hint";
        std::atomic<bool> s_menuHintRecorded{ false };

        std::vector<int> ParseRates(std::string_view text)
        {
            std::vector<int> out;
            while (!text.empty())
            {
                size_t comma = text.find(',');
                std::string item(text.substr(0, comma));
                text = comma == std::string_view::npos ? std::string_view() : text.substr(comma + 1);
                char* end = nullptr;
                long hz = std::strtol(item.c_str(), &end, 10);
                if (end != item.c_str() && hz > 0 && hz < 1000 && std::find(out.begin(), out.end(), int(hz)) == out.end())
                    out.push_back(int(hz));
            }
            return out;
        }

        std::string AppTable(const std::string& lastVersion, const std::vector<int>& notices)
        {
            // Only what a version looks like (a hand edit could hold a quote
            // or a newline, which would break the file).
            std::string version;
            if (!(lastVersion.empty() || lastVersion.size() > 64 ||
                    !std::all_of(lastVersion.begin(), lastVersion.end(), [](char c) { return std::isalnum(uint8_t(c)) || c == '.' || c == '-' || c == '+'; })))
                version = std::format("# The SpeedBreaker version that ran last (the game keeps this up to date).\n{} = \"{}\"\n",
                    kLastVersionKey, lastVersion);
            std::string rates;
            for (int hz : notices)
                rates += (rates.empty() ? "" : ",") + std::to_string(hz);
            if (!rates.empty())
                rates = std::format("# Screen refresh rates (Hz) the refresh-rate notice was closed for: it isn't shown for them again.\n"
                    "{} = \"{}\"\n", kRefreshNoticesKey, rates);
            std::string rumble;
            if (s_rumbleNoteShown.load(std::memory_order_relaxed))
                rumble = std::format("# The \"no rumble over USB\" note for an Xbox controller on a Mac was closed: it isn't shown again.\n"
                    "{} = true\n", kRumbleNoteKey);
            std::string hint;
            if (s_menuHintRecorded.load(std::memory_order_relaxed))
                hint = std::format("# The hint for opening the settings was closed, or the settings were opened: it isn't shown again.\n"
                    "{} = true\n", kMenuHintKey);
            if (version.empty() && rates.empty() && rumble.empty() && hint.empty())
                return "";
            return std::format("\n[{}]\n{}{}{}{}", kAppTable, version, rates, rumble, hint);
        }

        // `text` (a settings.toml) without its [app] table: from a line that
        // is [app] to the next table's line (or the end).
        std::string WithoutAppTable(std::string_view text)
        {
            std::string out;
            bool inApp = false;
            while (!text.empty())
            {
                size_t end = text.find('\n');
                std::string_view line = text.substr(0, end == std::string_view::npos ? text.size() : end + 1);
                text.remove_prefix(line.size());
                std::string_view trimmed = line;
                while (!trimmed.empty() && (trimmed.front() == ' ' || trimmed.front() == '\t'))
                    trimmed.remove_prefix(1);
                if (trimmed.starts_with("["))
                {
                    size_t close = trimmed.find(']');
                    std::string_view name = close == std::string_view::npos ? std::string_view() : trimmed.substr(1, close - 1);
                    while (!name.empty() && name.front() == ' ')
                        name.remove_prefix(1);
                    while (!name.empty() && name.back() == ' ')
                        name.remove_suffix(1);
                    inApp = name == kAppTable;
                }
                if (!inApp)
                    out += line;
            }
            while (out.size() >= 2 && out.ends_with("\n\n"))
                out.pop_back();
            return out;
        }

        std::mutex s_listenerMutex;
        std::vector<std::pair<uint32_t, std::shared_ptr<const Listener>>> s_listeners;
        uint32_t s_nextHandle = 1;

        std::string_view Trim(std::string_view s)
        {
            while (!s.empty() && (s.front() == ' ' || s.front() == '\t' || s.front() == '\n' || s.front() == '\r'))
                s.remove_prefix(1);
            while (!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\n' || s.back() == '\r'))
                s.remove_suffix(1);
            return s;
        }

        bool EqualsIgnoreCase(std::string_view a, std::string_view b)
        {
            return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](char x, char y) {
                return std::tolower(uint8_t(x)) == std::tolower(uint8_t(y));
            });
        }

        // strtod over the whole text; no NaN or infinity.
        std::optional<double> ParseNumber(std::string_view text)
        {
            std::string s(Trim(text));
            if (s.empty())
                return {};
            char* end = nullptr;
            errno = 0;
            double v = std::strtod(s.c_str(), &end);
            if (end != s.c_str() + s.size() || errno == ERANGE || !std::isfinite(v))
                return {};
            return v;
        }

        std::optional<double> ParseBool(std::string_view text)
        {
            text = Trim(text);
            for (const char* t : { "true", "on", "yes" })
                if (EqualsIgnoreCase(text, t))
                    return 1.0;
            for (const char* f : { "false", "off", "no" })
                if (EqualsIgnoreCase(text, f))
                    return 0.0;
            // Numbers as the old getenv checks read them: 0 off, anything else on.
            if (auto n = ParseNumber(text))
                return *n != 0.0 ? 1.0 : 0.0;
            return {};
        }

        const EnumEntry* FindEntry(const Option& o, double value)
        {
            for (const EnumEntry& e : o.entries)
                if (double(e.value) == value)
                    return &e;
            return nullptr;
        }

        const EnumEntry* FindToken(const Option& o, std::string_view token)
        {
            token = Trim(token);
            for (const EnumEntry& e : o.entries)
                if (EqualsIgnoreCase(token, e.token))
                    return &e;
            return nullptr;
        }

        // A number for a numeric enum (anisotropy): clamped to its range,
        // then the entry at or below it, as NFSMW_ANISOTROPY=<1..16> read.
        std::optional<double> EnumFromNumber(const Option& o, double n)
        {
            if (!(o.min < o.max))
                return {};  // tokens only
            n = std::clamp(std::round(n), o.min, o.max);
            const EnumEntry* best = nullptr;
            for (const EnumEntry& e : o.entries)
                if (e.value >= o.min && e.value <= n && (!best || e.value > best->value))
                    best = &e;
            if (!best)
                return {};
            return double(best->value);
        }

        // A value this option can hold: Bool 0/1, Int rounded and clamped,
        // Float clamped and rounded to 1e-4 (a menu slider's float steps
        // then save as 0.35, not 0.3499999940395355), Enum an entry's value.
        // Adding 0.0 turns -0.0 (a file's "-0.0", NFSMW_DEADZONE=-0) into 0,
        // which would otherwise be saved as "-0.0" and shown as "-0%".
        std::optional<double> Normalize(const Option& o, double v)
        {
            if (std::isnan(v))
                return {};
            switch (o.type)
            {
            case Type::Bool:
                return v != 0.0 ? 1.0 : 0.0;
            case Type::Int:
                return std::clamp(std::round(v), o.min, o.max) + 0.0;
            case Type::Float:
                return std::clamp(std::round(std::clamp(v, o.min, o.max) * 1e4) / 1e4, o.min, o.max) + 0.0;
            case Type::Enum:
                if (const EnumEntry* e = FindEntry(o, v))
                    return double(e->value);
                return {};
            case Type::Key:
                // No key, or a key of the table: the file holds its name.
                if (KeyCode(v) == keynames::kUnknown)
                    return {};
                return v;
            }
            return {};
        }

        // What the option accepts, for log lines and the file's comments.
        std::string RangeText(const Option& o)
        {
            switch (o.type)
            {
            case Type::Bool:
                return "true or false";
            case Type::Int:
                return std::format("a whole number from {} to {}", o.min, o.max);
            case Type::Float:
                return std::format("a number from {} to {}", o.min, o.max);
            case Type::Enum:
            {
                std::string text = "one of ";
                for (size_t e = 0; e < o.entries.size(); e++)
                    text += std::format("{}\"{}\"", e ? ", " : "", o.entries[e].token);
                if (o.min < o.max)
                    text += std::format(", or a number from {} to {}", o.min, o.max);
                return text;
            }
            case Type::Key:
                return "a key name such as \"w\", \"left_shift\" or \"keypad_1\", or \"none\" (user/key_names.h lists them)";
            }
            return "";
        }

        // Text (the environment, or a string in the file) as a value of the
        // option's kind, not yet clamped: Bool 0/1, Int and Float the
        // number, Enum an entry's value ("16x", "linear", or a number for a
        // numeric enum).
        std::optional<double> RawFromText(const Option& o, std::string_view text)
        {
            switch (o.type)
            {
            case Type::Bool:
                return ParseBool(text);
            case Type::Int:
            case Type::Float:
                return ParseNumber(text);
            case Type::Enum:
                if (const EnumEntry* e = FindToken(o, text))
                    return double(e->value);
                if (auto n = ParseNumber(text))
                    return EnumFromNumber(o, *n);
                return {};
            case Type::Key:
                if (uint16_t code = keynames::Code(text); code != keynames::kUnknown)
                    return double(code);
                return {};
            }
            return {};
        }

        // A TOML value, the same way: strings through RawFromText ("on",
        // "16x"), numbers and booleans as they are.
        std::optional<double> RawFromToml(const Option& o, const toml::node& node)
        {
            if (auto s = node.as_string())
                return RawFromText(o, s->get());
            if (auto b = node.as_boolean())
                return o.type == Type::Bool ? std::optional<double>(b->get() ? 1.0 : 0.0) : std::nullopt;
            std::optional<double> n;
            if (auto i = node.as_integer())
                n = double(i->get());
            else if (auto f = node.as_floating_point(); f && std::isfinite(f->get()))
                n = f->get();
            if (!n)
                return {};
            switch (o.type)
            {
            case Type::Bool:
                return *n != 0.0 ? 1.0 : 0.0;
            case Type::Int:
            case Type::Float:
                return n;
            case Type::Enum:
                return EnumFromNumber(o, *n);
            case Type::Key:
                return {};  // names only
            }
            return {};
        }

        // A raw value normalised (clamped, rounded), with a log line naming
        // `source` when it couldn't be used or had to be changed.
        std::optional<double> Accept(const Option& o, std::optional<double> raw, const std::string& source, bool log)
        {
            if (!raw)
            {
                if (log)
                    fprintf(stderr, "[settings] %s: not %s; ignored\n", source.c_str(), RangeText(o).c_str());
                return {};
            }
            std::optional<double> v = Normalize(o, *raw);
            if (log && v && (o.type == Type::Int || o.type == Type::Float) && std::abs(*v - *raw) > 1e-4)
            {
                if (*raw < o.min || *raw > o.max)
                    fprintf(stderr, "[settings] %s: out of range (%s to %s); using %s\n", source.c_str(),
                        std::format("{}", o.min).c_str(), std::format("{}", o.max).c_str(), std::format("{}", *v).c_str());
                else
                    fprintf(stderr, "[settings] %s: rounded to %s\n", source.c_str(), std::format("{}", *v).c_str());
            }
            return v;
        }

        std::string NodeText(const toml::node& node)
        {
            if (auto b = node.as_boolean())
                return b->get() ? "true" : "false";
            if (auto i = node.as_integer())
                return std::format("{}", i->get());
            if (auto f = node.as_floating_point())
                return std::format("{}", f->get());
            if (auto s = node.as_string())
                return std::format("\"{}\"", s->get());
            if (node.is_table())
                return "(a table)";
            if (node.is_array())
                return "(an array)";
            return "(a date or time)";
        }

        // The n-th (from 1) 'x'-separated field: NFSMW_WINDOW=3440x1440.
        std::optional<std::string_view> EnvField(std::string_view value, int field)
        {
            if (field <= 0)
                return value;
            for (int n = 1; ; n++)
            {
                size_t x = value.find_first_of("xX");
                if (n == field)
                    return value.substr(0, x);
                if (x == std::string_view::npos)
                    return {};
                value.remove_prefix(x + 1);
            }
        }

        // Reads option i's environment variable into s_envValue/s_envSet.
        // Under s_mutex. The runtime never calls setenv, so getenv is safe.
        void ReadEnvLocked(size_t i, bool log)
        {
            const Option& o = kOptions[i];
            s_envSet[i].store(false, std::memory_order_relaxed);
            if (!o.env)
                return;  // a Key option: the file alone
            const char* v = std::getenv(o.env);
            if (!v)
                return;
            std::optional<std::string_view> field = EnvField(v, o.envField);
            if (!field)
                return;
            std::string source = std::format("{}={} ({}.{})", o.env, v, o.table, o.key);
            // Quiet before Load(): Load() reads it again and logs.
            std::optional<double> value = Accept(o, RawFromText(o, *field), source, log);
            if (!value)
                return;
            s_envValue[i].store(*value, std::memory_order_relaxed);
            s_envSet[i].store(true, std::memory_order_relaxed);
            if (log)
                fprintf(stderr, "[settings] %s overrides %s.%s for this run\n", o.env, o.table, o.key);
        }

        // Publishes option i's effective value. Under s_mutex. Returns
        // whether it changed.
        bool RecomputeLocked(size_t i)
        {
            if (kOptions[i].apply == Apply::Restart && s_frozen)
                return false;  // keeps its launch value until the next run
            double v = s_envSet[i].load(std::memory_order_relaxed) ? s_envValue[i].load(std::memory_order_relaxed)
                                                                    : s_stored[i].load(std::memory_order_relaxed);
            return detail::g_effective[i].exchange(v, std::memory_order_relaxed) != v;
        }

        // Defaults plus the environment, for anything that runs before
        // Load(). Under s_mutex.
        void EnsureInitLocked(const char* reason)
        {
            if (detail::g_state.load(std::memory_order_relaxed) != 0)
                return;
            fprintf(stderr, "[settings] %s before settings::Load(): the environment and defaults only\n", reason);
            for (size_t i = 0; i < kCount; i++)
            {
                s_stored[i].store(Default(i), std::memory_order_relaxed);
                s_baseline[i] = Default(i);
                ReadEnvLocked(i, false);
                RecomputeLocked(i);
            }
            detail::g_generation.fetch_add(1, std::memory_order_release);
            detail::g_state.store(1, std::memory_order_release);
        }

        void EnsureInit(const char* reason)
        {
            if (detail::g_state.load(std::memory_order_acquire) != 0)
                return;
            std::lock_guard lock(s_mutex);
            EnsureInitLocked(reason);
        }

        void Notify(std::span<const Id> ids)
        {
            if (ids.empty())
                return;
            // Copied so a listener can Subscribe/Unsubscribe without deadlock.
            std::vector<std::shared_ptr<const Listener>> listeners;
            {
                std::lock_guard lock(s_listenerMutex);
                for (auto& [handle, listener] : s_listeners)
                    listeners.push_back(listener);
            }
            for (Id id : ids)
                for (auto& listener : listeners)
                    (*listener)(id);
        }

        bool ParseTomlTable(std::string_view text, const std::filesystem::path& path,
            toml::table& root, std::string& error, toml::source_position& where)
        {
#if TOML_EXCEPTIONS
            try
            {
                root = toml::parse(text, path.string());
                return true;
            }
            catch (const toml::parse_error& e)
            {
                error = e.description();
                where = e.source().begin;
                return false;
            }
#else
            toml::parse_result result = toml::parse(text, path.string());
            if (result)
            {
                root = std::move(result).table();
                return true;
            }
            error = result.error().description();
            where = result.error().source().begin;
            return false;
#endif
        }

        // settings.toml is ~3 KB; anything this big isn't one.
        constexpr size_t kMaxFileSize = 1 << 20;

        enum class ReadStatus { Ok, Missing, Failed };

        // Reads a settings file into `out`; on Failed, `error` says why.
        // Only a regular file: opening a FIFO blocks until a writer comes
        // (the game would hang at launch), and /dev/zero never ends. O_NONBLOCK
        // makes the open itself return at once; it changes nothing for reads
        // of a regular file.
        ReadStatus ReadFile(const std::filesystem::path& path, std::string& out, std::string& error)
        {
            int fd = platform::OpenFile(path, O_RDONLY | O_CLOEXEC | O_NONBLOCK);
            if (fd < 0)
            {
                if (errno == ENOENT)
                    return ReadStatus::Missing;
                error = strerror(errno);
                return ReadStatus::Failed;
            }
            platform::FileInfo st;
            if (platform::InfoOf(fd, st) != 0)
                error = strerror(errno);
            else if (st.directory)
                error = "it's a folder";
            else if (!st.regular)
                error = "it isn't a regular file";
            else if (st.size > kMaxFileSize)
                error = std::format("it's {} KB, too big for a settings file", st.size / 1024);
            if (!error.empty())
            {
                close(fd);
                return ReadStatus::Failed;
            }
            char buffer[4096];
            for (;;)
            {
                ssize_t n = read(fd, buffer, sizeof(buffer));
                if (n < 0 && errno == EINTR)
                    continue;
                if (n < 0)
                {
                    error = strerror(errno);
                    break;
                }
                if (n == 0)
                    break;
                out.append(buffer, size_t(n));
                if (out.size() > kMaxFileSize)  // grew after the fstat
                {
                    error = "it's too big for a settings file";
                    break;
                }
            }
            close(fd);
            return error.empty() ? ReadStatus::Ok : ReadStatus::Failed;
        }

        std::string TomlValue(const Option& o, double v)
        {
            switch (o.type)
            {
            case Type::Bool:
                return v != 0.0 ? "true" : "false";
            case Type::Int:
                return std::format("{}", int64_t(v));
            case Type::Float:
            {
                std::string s = std::format("{}", v);  // shortest round trip
                if (s.find_first_of(".e") == std::string::npos)
                    s += ".0";  // a TOML float, not an integer
                return s;
            }
            case Type::Enum:
                if (const EnumEntry* e = FindEntry(o, v))
                    return std::format("\"{}\"", e->token);
                if (const EnumEntry* e = FindEntry(o, Default(size_t(o.id))))
                    return std::format("\"{}\"", e->token);
                return std::format("\"{}\"", FindEntry(o, o.defaultValue)->token);
            case Type::Key:
            {
                uint16_t code = KeyCode(v);
                if (code == keynames::kUnknown)
                    code = KeyCode(o.defaultValue);
                return std::format("\"{}\"", keynames::Token(code));  // [a-z0-9_]+: nothing to escape
            }
            }
            return "";
        }

        std::string Serialize(const std::array<double, kCount>& values, bool* outKeepingLegacy = nullptr)
        {
            bool keepOldLegacy = false;
            std::array<std::optional<double>, kLegacyPadKeyCount> legacyValues{};
            std::array<bool, kKeySlotCount> legacyExplicit{};
            std::string lastVersion;
            std::vector<int> notices;
            {
                std::lock_guard lock(s_mutex);
                lastVersion = LastVersionText();
                notices = RefreshNoticesList();
                keepOldLegacy = s_legacyPending.load(std::memory_order_relaxed) &&
                    !s_legacyTypeKnown.load(std::memory_order_relaxed);
                if (keepOldLegacy)
                {
                    legacyValues = s_legacyValues;
                    legacyExplicit = s_legacyExplicitKeys;
                }
            }
            if (outKeepingLegacy)
                *outKeepingLegacy = keepOldLegacy;

            std::string out =
                "# SpeedBreaker settings, written by the game's settings menu. Hand edits\n"
                "# are fine while the game is closed; unknown keys are dropped on the next\n"
                "# save. The environment variable after an option overrides it for one run\n"
                "# without changing this file.\n";
            const char* table = "";
            bool wroteInTable = false;
            bool flushedLegacy = false;
            auto flushLegacyKeys = [&]() {
                if (!keepOldLegacy || flushedLegacy)
                    return;
                flushedLegacy = true;
                const Option& keyProto = kOptions[kKeySlotFirst];
                for (const LegacyPadKey& k : kLegacyKeys)
                {
                    const size_t idx = size_t(k.pad) * 2 + (k.secondary ? 1 : 0);
                    if (!legacyValues[idx])
                        continue;
                    if (wroteInTable)
                        out += "\n";
                    out += std::format("{} = {}\n", k.legacyKey, TomlValue(keyProto, *legacyValues[idx]));
                    wroteInTable = true;
                }
            };
            for (size_t i = 0; i < kCount; i++)
            {
                const Option& o = kOptions[i];
                if (std::string_view(o.table) != table)
                {
                    if (std::string_view(table) == "keys")
                        flushLegacyKeys();
                    table = o.table;
                    out += std::format("\n[{}]\n", table);
                    wroteInTable = false;
                }
                if (keepOldLegacy && std::string_view(o.table) == "keys" &&
                    i >= kKeySlotFirst && i < kKeySlotFirst + kKeySlotCount &&
                    !legacyExplicit[i - kKeySlotFirst])
                    continue;
                if (wroteInTable)
                    out += "\n";
                std::string range = RangeText(o);
                range[0] = char(std::toupper(uint8_t(range[0])));
                std::string override = o.env ? std::format(" ({}{})", o.env, o.apply == Apply::Restart ? "; applies at the next launch" : "") : "";
                out += std::format("# {}: {}\n# {}.{}\n", o.label, o.description, range, override);
                out += std::format("{} = {}\n", o.key, TomlValue(o, values[i]));
                wroteInTable = true;
            }
            if (std::string_view(table) == "keys")
                flushLegacyKeys();
            return out + AppTable(lastVersion, notices);
        }

        // Where a save of `path` goes: through a symlinked settings.toml
        // (dotfiles kept elsewhere) to the file it points at, since a rename
        // over the link would replace it with a plain file. A relative link
        // is relative to its own directory, as the kernel reads it; a
        // dangling one still names where the file belongs.
        std::filesystem::path SaveTarget(const std::filesystem::path& path)
        {
            std::filesystem::path p = path;
            for (int hops = 0; hops < 8; hops++)  // a loop of links: the rename replaces the last one
            {
                std::error_code ec;
                if (!std::filesystem::is_symlink(std::filesystem::symlink_status(p, ec)))
                    break;
                std::filesystem::path link = std::filesystem::read_symlink(p, ec);
                if (ec || link.empty())
                    break;
                p = link.is_absolute() ? link : p.parent_path() / link;
            }
            return p;
        }

        // Removes what crashed saves left next to `target`: settings.toml.tmp
        // (the name before per-process ones) and any settings.toml.<pid>.tmp
        // a minute old. A save takes milliseconds, so a younger one may be
        // another instance's save in progress.
        void RemoveStaleTemps(const std::filesystem::path& target)
        {
            std::string prefix = target.filename().string() + ".";
            std::filesystem::path dir = target.parent_path().empty() ? std::filesystem::path(".") : target.parent_path();
            auto now = std::filesystem::file_time_type::clock::now();
            std::error_code ec;
            for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
            {
                std::string file = it->path().filename().string();
                if (file != prefix + "tmp")
                {
                    if (file.size() <= prefix.size() + 4 || !file.starts_with(prefix) || !file.ends_with(".tmp"))
                        continue;
                    std::string_view pid = std::string_view(file).substr(prefix.size(), file.size() - prefix.size() - 4);
                    if (!std::all_of(pid.begin(), pid.end(), [](char c) { return c >= '0' && c <= '9'; }))
                        continue;
                    std::error_code timeError;
                    auto written = std::filesystem::last_write_time(it->path(), timeError);
                    if (timeError || now - written < std::chrono::minutes(1))
                        continue;
                }
                std::error_code removeError;
                if (std::filesystem::remove(it->path(), removeError))
                    fprintf(stderr, "[settings] removed %s, left by a save that didn't finish\n", file.c_str());
            }
        }

        // Writes `path` so that it's always either the old file or the whole
        // new one: a temporary file in the same directory (rename is atomic
        // only within one file system), flushed to disk before the rename
        // (else a crash can leave the renamed file empty), then the
        // directory, so the rename itself survives a power cut. The
        // temporary file is this process's own (settings.toml.<pid>.tmp,
        // created exclusively): with one shared name, two instances of the
        // game saving at once write into the same file, and one renames the
        // other's half-written text into place. Returns "" or why it failed.
        std::string WriteAtomically(const std::filesystem::path& path, std::string_view text)
        {
            std::filesystem::path target = SaveTarget(path);
            std::error_code ec;
            std::filesystem::path dir = target.parent_path();
            if (!dir.empty())
            {
                std::filesystem::create_directories(dir, ec);
                if (ec)
                    return std::format("can't create {}: {}", dir.string(), ec.message());
            }
            RemoveStaleTemps(target);
            std::filesystem::path temp = target;
            temp += std::format(".{}.tmp", long(getpid()));
            int fd = platform::OpenFile(temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            if (fd < 0 && errno == EEXIST)
            {
                // Saves within a process are serialised, so this was left by
                // a crashed process that had the same pid.
                platform::RemoveFile(temp);
                fd = platform::OpenFile(temp, O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0644);
            }
            if (fd < 0)
                return std::format("can't write {}: {}", target.string(), strerror(errno));
            int error = 0;
            for (size_t done = 0; !error && done < text.size();)
            {
                ssize_t n = write(fd, text.data() + done, text.size() - done);
                if (n > 0)
                    done += size_t(n);
                else if (n < 0 && errno == EINTR)
                    continue;
                else
                    error = n == 0 ? EIO : errno;
            }
#ifdef __APPLE__
            // fsync on macOS doesn't flush the drive's cache; F_FULLFSYNC does
            // (not every file system supports it).
            if (!error && fcntl(fd, F_FULLFSYNC) != 0 && fsync(fd) != 0)
                error = errno;
#else
            if (!error && fsync(fd) != 0)
                error = errno;
#endif
            if (close(fd) != 0 && !error)
                error = errno;
            if (error)
            {
                platform::RemoveFile(temp);
                return std::format("can't write {}: {}", target.string(), strerror(error));
            }
            // (Windows: MoveFileExW, which replaces the old file in one step
            // too; a plain _wrename would fail on every save after the first.)
            if ((error = platform::AtomicReplace(temp, target)) != 0)
            {
                platform::RemoveFile(temp);
                return std::format("can't replace {}: {}", target.string(), strerror(error));
            }
#ifdef _WIN32
            platform::SyncDirectory(dir);  // (nothing to do on NTFS)
#else
            if (int dirFd = open(dir.empty() ? "." : dir.c_str(), O_RDONLY | O_CLOEXEC); dirFd >= 0)
            {
                fsync(dirFd);  // best effort: some file systems refuse it on directories
                close(dirFd);
            }
#endif
            return "";
        }

        int Decimals(double step)
        {
            int d = 0;
            for (double s = step; d < 6 && std::abs(s - std::round(s)) > 1e-9; s *= 10)
                d++;
            return d;
        }
    }

    namespace detail
    {
        constinit std::atomic<uint8_t> g_state{ 0 };
        constinit std::atomic<double> g_effective[kCount]{};
        constinit std::atomic<uint64_t> g_generation{ 0 };
        static_assert(std::atomic<double>::is_always_lock_free);

        void InitBeforeLoad(Id first)
        {
            std::lock_guard lock(s_mutex);
            if (g_state.load(std::memory_order_relaxed) != 0)
                return;
            const Option& o = kOptions[size_t(first)];
            EnsureInitLocked(std::format("{}.{} was read", o.table, o.key).c_str());
        }
    }

    std::span<const Option> Options()
    {
        return kOptions;
    }

    std::span<const Id> MenuOrder()
    {
        return kMenuOrder;
    }

    const Option& Info(Id id)
    {
        return kOptions[size_t(id)];
    }

    const Option* Find(std::string_view table, std::string_view key)
    {
        for (const Option& o : kOptions)
            if (table == o.table && key == o.key)
                return &o;
        return nullptr;
    }

    const char* CategoryName(Category category)
    {
        switch (category)
        {
        case Category::Display: return "Display";
        case Category::Graphics: return "Graphics";
        case Category::Audio: return "Audio";
        case Category::Input: return "Input";
        case Category::Controls: return "Controls";
        case Category::Wheel: return "Wheel";
        case Category::Game: return "Game";
        case Category::Achievements: return "Achievements";
        case Category::Fixes: return "Fixes";
        case Category::Mods: return "Mods";
        case Category::Advanced: return "Advanced";
        default: return "";
        }
    }

    double GetStoredValue(Id id)
    {
        EnsureInit("a stored value was read");
        return s_stored[size_t(id)].load(std::memory_order_relaxed);
    }

    bool IsDefault(Id id)
    {
        return GetStoredValue(id) == Default(size_t(id));
    }

    void SetDeviceDefault(Id id, double value, std::string_view why)
    {
        size_t i = size_t(id);
        const Option& o = kOptions[i];
        std::optional<double> v = Normalize(o, value);
        if (!v)
            return;
        std::string note;
        bool changed = false;
        {
            std::lock_guard lock(s_mutex);
            double previous = Default(i);
            s_deviceDefault[i].store(*v, std::memory_order_relaxed);
            s_hasDeviceDefault[i].store(true, std::memory_order_release);
            if (detail::g_state.load(std::memory_order_relaxed) == 2)
            {
                // After Load (a GPU's defaults: its device exists only once
                // the window does): the stored value becomes what Load would
                // have given, unless the file holds the option, something
                // set it since, or it applies at a restart.
                double stored = s_stored[i].load(std::memory_order_relaxed);
                if (s_inFile[i])
                    note = std::format("; settings.toml's {} stays", TomlValue(o, stored));
                else if (stored != previous || s_baseline[i] != previous)
                    note = std::format("; {} (set since the start) stays", TomlValue(o, stored));
                else if (o.apply == Apply::Restart)
                    note = "; too late for this run's stored value";
                else if (stored != *v)
                {
                    s_stored[i].store(*v, std::memory_order_relaxed);
                    s_baseline[i] = *v;  // not a change to save: Save would write it, a later Load give it
                    changed = RecomputeLocked(i);
                    detail::g_generation.fetch_add(1, std::memory_order_release);
                }
            }
            if (s_envSet[i].load(std::memory_order_relaxed))
                note += std::format("; {} overrides it for this run", o.env);
        }
        fprintf(stderr, "[settings] %s.%s defaults to %s on this device (%s)%s\n", o.table, o.key, TomlValue(o, *v).c_str(),
            std::string(why).c_str(), note.c_str());
        if (changed)
            Notify({ &id, 1 });
    }

    double DefaultValue(Id id)
    {
        return Default(size_t(id));
    }

    const char* EnvOverride(Id id)
    {
        EnsureInit("an override was checked");
        return s_envSet[size_t(id)].load(std::memory_order_relaxed) ? kOptions[size_t(id)].env : nullptr;
    }

    bool RestartPending(Id id)
    {
        size_t i = size_t(id);
        EnsureInit("a restart was checked");
        const bool env = s_envSet[i].load(std::memory_order_relaxed);
        const double stored = s_stored[i].load(std::memory_order_relaxed);
        if (kOptions[i].apply != Apply::Restart)
            return false;
        if (!env && stored != detail::g_effective[i].load(std::memory_order_relaxed))
            return true;
        // On (the value for this run under an override) with mod files waiting.
        const double on =
            env ? detail::g_effective[i].load(std::memory_order_relaxed) : stored;
        return s_modWaiting[i].load(std::memory_order_relaxed) && on != 0;
    }

    void SetModWaiting(Id id, bool waiting)
    {
        s_modWaiting[size_t(id)].store(waiting, std::memory_order_relaxed);
    }

    bool AnyRestartPending()
    {
        for (const Option& o : kOptions)
            if (!o.hidden && RestartPending(o.id))
                return true;
        return false;
    }

    bool Dirty()
    {
        std::lock_guard lock(s_mutex);
        EnsureInitLocked("settings were checked for changes");
        for (size_t i = 0; i < kCount; i++)
            if (s_stored[i].load(std::memory_order_relaxed) != s_baseline[i])
                return true;
        return false;
    }

    SetResult Set(Id id, double value)
    {
        size_t i = size_t(id);
        const Option& o = kOptions[i];
        std::optional<double> v = Normalize(o, value);
        if (!v)
            return SetResult::Invalid;
        bool changed;
        SetResult result;
        {
            std::lock_guard lock(s_mutex);
            EnsureInitLocked("a setting was set");
            if (s_stored[i].load(std::memory_order_relaxed) == *v)
                return SetResult::Unchanged;
            if (i >= kKeySlotFirst && i < kKeySlotFirst + kKeySlotCount)
                s_legacyExplicitKeys[i - kKeySlotFirst] = true;
            s_stored[i].store(*v, std::memory_order_relaxed);
            changed = RecomputeLocked(i);
            if (s_envSet[i].load(std::memory_order_relaxed))
                result = SetResult::Overridden;
            else
                result = detail::g_effective[i].load(std::memory_order_relaxed) == *v ? SetResult::Applied : SetResult::Deferred;
            detail::g_generation.fetch_add(1, std::memory_order_release);
        }
        if (changed)
            Notify({ &id, 1 });
        return result;
    }

    SetResult Reset(Id id)
    {
        return Set(id, Default(size_t(id)));
    }

    void ResetAll()
    {
        for (const Option& o : kOptions)
            Reset(o.id);
    }

    double StepValue(Id id, double value, int delta)
    {
        const Option& o = kOptions[size_t(id)];
        switch (o.type)
        {
        case Type::Bool:
            return delta == 0 ? (value != 0.0 ? 1.0 : 0.0) : value != 0.0 ? 0.0 : 1.0;
        case Type::Enum:
        {
            ptrdiff_t index = 0;
            for (size_t e = 0; e < o.entries.size(); e++)
                if (double(o.entries[e].value) == value)
                    index = ptrdiff_t(e);
            index = std::clamp<ptrdiff_t>(index + delta, 0, ptrdiff_t(o.entries.size()) - 1);
            return double(o.entries[size_t(index)].value);
        }
        case Type::Int:
        case Type::Float:
        {
            double v = std::isnan(value) ? Default(size_t(id)) : std::clamp(value, o.min, o.max);
            // Its place on the step grid, fractional between points. Within
            // float error of a point (0.3 / 0.05 is 5.999...) it's on it.
            double position = (v - o.min) / o.step;
            if (double nearest = std::round(position); std::abs(position - nearest) < 1e-6)
                position = nearest;
            // Between points, the first press goes only to the next point
            // that way: 58 goes to 60 or 55, not 65 or 50.
            double index = delta > 0 ? std::floor(position) + delta : delta < 0 ? std::ceil(position) + delta : position;
            return *Normalize(o, o.min + index * o.step);  // not NaN: v and step are finite
        }
        case Type::Key:
            return value;  // a key has no neighbour: the menu takes a key press instead
        }
        return value;
    }

    std::string FormatValue(Id id, double value)
    {
        const Option& o = kOptions[size_t(id)];
        std::string_view unit = o.unit ? o.unit : "";
        switch (o.type)
        {
        case Type::Bool:
            return value != 0.0 ? "On" : "Off";
        case Type::Enum:
            if (const EnumEntry* e = FindEntry(o, value))
                return e->label;
            return "?";
        case Type::Key:
        {
            uint16_t code = KeyCode(value);
            return code == keynames::kUnknown ? "?" : keynames::Token(code);
        }
        case Type::Int:
        case Type::Float:
            break;
        }
        // Clamped first: a value out of range would overflow the integer
        // cast (undefined behaviour), and -0.0 would show as "-0".
        if (std::isnan(value))
            return "?";
        value = std::clamp(value, o.min, o.max) + 0.0;
        if (o.type == Type::Int)
        {
            int64_t n = std::llround(value);
            if (unit == "%")
                return std::format("{}%", n);
            // A range around zero (Brightness) shows its sign: -2, 0, +2.
            if (o.min < 0 && n > 0)
                return unit.empty() ? std::format("+{}", n) : std::format("+{} {}", n, unit);
            return unit.empty() ? std::format("{}", n) : std::format("{} {}", n, unit);
        }
        if (unit == "%")
            return std::format("{:.{}f}%", value * 100, Decimals(o.step * 100));
        return unit.empty() ? std::format("{:.{}f}", value, Decimals(o.step))
                            : std::format("{:.{}f} {}", value, Decimals(o.step), unit);
    }

    uint32_t Subscribe(Listener listener)
    {
        std::lock_guard lock(s_listenerMutex);
        uint32_t handle = s_nextHandle++;
        s_listeners.emplace_back(handle, std::make_shared<const Listener>(std::move(listener)));
        return handle;
    }

    void Unsubscribe(uint32_t handle)
    {
        std::lock_guard lock(s_listenerMutex);
        std::erase_if(s_listeners, [handle](const auto& l) { return l.first == handle; });
    }

    std::filesystem::path DefaultPath()
    {
        return GetUserPath() / "settings.toml";
    }

    bool Load()
    {
        return Load(DefaultPath());
    }

    namespace
    {
        void ApplyLegacyKeys(int controlType,
            const std::array<std::optional<double>, kLegacyPadKeyCount>& legacyValues,
            const std::array<bool, kKeySlotCount>& explicitKeys,
            std::array<std::optional<double>, kCount>& target)
        {
            using namespace game::keys;
            const int t = NormalizeControlType(controlType);
            auto legacyPad = [&](PadInput pad, bool secondary) -> std::optional<double> {
                const size_t idx = size_t(pad) * 2 + (secondary ? 1 : 0);
                return idx < legacyValues.size() ? legacyValues[idx] : std::nullopt;
            };
            auto setIfMissing = [&](Id id, std::optional<double> val) {
                const size_t slot = size_t(id) - kKeySlotFirst;
                if (val && slot < kKeySlotCount && !explicitKeys[slot])
                    target[size_t(id)] = *val;
            };

            for (const Entry& e : kEntries)
            {
                const PadInput pad = PadInputFor(e.op, t);
                setIfMissing(e.id, legacyPad(pad, false));
                if ((t == 1 || t == 6) && e.op == Operation::LookBack)
                {
                    // Types 1 & 6 map both Y and LB to Look Back in v0.2.8.
                    if (auto lb = legacyPad(PadInput::LB, false); lb && *lb != double(keynames::kNone))
                        setIfMissing(e.id2, lb);
                    else
                        setIfMissing(e.id2, legacyPad(pad, true));
                }
                else if (e.op != Operation::MenuBack && e.op != Operation::MapBack)
                {
                    setIfMissing(e.id2, legacyPad(pad, true));
                }
            }

            // Menu Back & Map Back secondary: keep b_2 if non-none, else carry old `back`
            // (unless none, keeping Escape as secondary default).
            for (Id back2Id : { Id::KeyMenuBack2, Id::KeyMapBack2 })
            {
                if (!explicitKeys[size_t(back2Id) - kKeySlotFirst])
                {
                    if (auto b2 = legacyPad(PadInput::B, true); b2 && *b2 != double(keynames::kNone))
                        target[size_t(back2Id)] = *b2;
                    else if (auto back = legacyPad(PadInput::Back, false); back && *back != double(keynames::kNone))
                        target[size_t(back2Id)] = *back;
                }
            }

            // Menu D-pad secondary fills from Left Stick when dpad_*_2 is unset/none and distinct.
            auto fillMenuSecondary = [&](Id menu1, Id menu2, PadInput stickIn) {
                if (explicitKeys[size_t(menu2) - kKeySlotFirst])
                    return;
                if (!target[size_t(menu2)] || *target[size_t(menu2)] == double(keynames::kNone))
                {
                    if (auto stick = legacyPad(stickIn, false); stick && *stick != double(keynames::kNone))
                    {
                        const double primary = target[size_t(menu1)].value_or(Default(size_t(menu1)));
                        if (*stick != primary)
                            target[size_t(menu2)] = *stick;
                    }
                }
            };
            fillMenuSecondary(Id::KeyMenuUp, Id::KeyMenuUp2, PadInput::LeftStickUp);
            fillMenuSecondary(Id::KeyMenuDown, Id::KeyMenuDown2, PadInput::LeftStickDown);
            fillMenuSecondary(Id::KeyMenuLeft, Id::KeyMenuLeft2, PadInput::LeftStickLeft);
            fillMenuSecondary(Id::KeyMenuRight, Id::KeyMenuRight2, PadInput::LeftStickRight);
        }

        // Aliases for key names from prior releases (v0.2.9/v0.2.10 `controller.gas`
        // and pre-split `menu_zoom_*` / `menu_cam_*` test builds).
        struct LegacyAlias
        {
            const char* table;
            const char* oldKey;
            Id targets[3];
            uint8_t count;
            const char* skipIfDefaultToken;  // nullptr = always carry unless target was set explicitly
        };
        constexpr LegacyAlias kLegacyAliases[] = {
            { "controller", "gas",             { Id::PadGas }, 1, nullptr },
            { "controller", "gas_2",           { Id::PadGas2 }, 1, nullptr },
            { "controller", "menu_zoom_in",    { Id::PadMenuTabNext, Id::PadShowcaseZoomIn, Id::PadMapZoomIn }, 3, nullptr },
            { "controller", "menu_zoom_in_2",  { Id::PadMenuTabNext2, Id::PadShowcaseZoomIn2, Id::PadMapZoomIn2 }, 3, nullptr },
            { "controller", "menu_zoom_out",   { Id::PadMenuTabPrev, Id::PadShowcaseZoomOut, Id::PadMapZoomOut }, 3, nullptr },
            { "controller", "menu_zoom_out_2", { Id::PadMenuTabPrev2, Id::PadShowcaseZoomOut2, Id::PadMapZoomOut2 }, 3, nullptr },
            { "controller", "menu_cam_up",     { Id::PadCarCamUp, Id::PadMapCursorUp }, 2, nullptr },
            { "controller", "menu_cam_up_2",   { Id::PadCarCamUp2, Id::PadMapCursorUp2 }, 2, nullptr },
            { "controller", "menu_cam_down",   { Id::PadCarCamDown, Id::PadMapCursorDown }, 2, nullptr },
            { "controller", "menu_cam_down_2", { Id::PadCarCamDown2, Id::PadMapCursorDown2 }, 2, nullptr },
            { "controller", "menu_cam_left",   { Id::PadCarCamLeft, Id::PadMapCursorLeft }, 2, nullptr },
            { "controller", "menu_cam_left_2", { Id::PadCarCamLeft2, Id::PadMapCursorLeft2 }, 2, nullptr },
            { "controller", "menu_cam_right",  { Id::PadCarCamRight, Id::PadMapCursorRight }, 2, nullptr },
            { "controller", "menu_cam_right_2",{ Id::PadCarCamRight2, Id::PadMapCursorRight2 }, 2, nullptr },
            { "keys", "menu_zoom_in",          { Id::KeyShowcaseZoomIn, Id::KeyMapZoomIn }, 2, nullptr },
            { "keys", "menu_zoom_in",          { Id::KeyMenuTabNext }, 1, "w" },
            { "keys", "menu_zoom_in_2",        { Id::KeyShowcaseZoomIn2, Id::KeyMapZoomIn2, Id::KeyMenuTabNext2 }, 3, "none" },
            { "keys", "menu_zoom_out",         { Id::KeyShowcaseZoomOut, Id::KeyMapZoomOut }, 2, nullptr },
            { "keys", "menu_zoom_out",         { Id::KeyMenuTabPrev }, 1, "s" },
            { "keys", "menu_zoom_out_2",       { Id::KeyShowcaseZoomOut2, Id::KeyMapZoomOut2, Id::KeyMenuTabPrev2 }, 3, "none" },
            { "keys", "menu_cam_up",           { Id::KeyCarCamUp }, 1, nullptr },
            { "keys", "menu_cam_up",           { Id::KeyMapCursorUp }, 1, "o" },
            { "keys", "menu_cam_up_2",         { Id::KeyCarCamUp2, Id::KeyMapCursorUp2 }, 2, "none" },
            { "keys", "menu_cam_down",         { Id::KeyCarCamDown }, 1, nullptr },
            { "keys", "menu_cam_down",         { Id::KeyMapCursorDown }, 1, "l" },
            { "keys", "menu_cam_down_2",       { Id::KeyCarCamDown2, Id::KeyMapCursorDown2 }, 2, "none" },
            { "keys", "menu_cam_left",         { Id::KeyCarCamLeft }, 1, nullptr },
            { "keys", "menu_cam_left",         { Id::KeyMapCursorLeft }, 1, "k" },
            { "keys", "menu_cam_left_2",       { Id::KeyCarCamLeft2, Id::KeyMapCursorLeft2 }, 2, "none" },
            { "keys", "menu_cam_right",        { Id::KeyCarCamRight }, 1, nullptr },
            { "keys", "menu_cam_right",        { Id::KeyMapCursorRight }, 1, "semicolon" },
            { "keys", "menu_cam_right_2",      { Id::KeyCarCamRight2, Id::KeyMapCursorRight2 }, 2, "none" },
        };

        // v0.2.11 had one set of menu keys for the menus, the shops and the World
        // Map, and wrote every row into the file, the defaults too. Two of those
        // defaults (LB's Q and RB's E) are the shop tabs' keys now: left beside
        // them, E in a shop would change the tab and open the Showcase at once.
        struct V211MenuKey
        {
            Id id;
            const char* oldDefault;  // nullptr: a controller row, whose default is still the same
            Id map;                  // the World Map's row that does this now (Count: none)
        };
        constexpr V211MenuKey kV211MenuKeys[] = {
            { Id::KeyMenuPrevTab, "q", Id::Count },
            { Id::KeyMenuNextTab, "e", Id::Count },
            { Id::KeyMenuAccept, "space", Id::KeyMapGps },
            { Id::KeyMenuAccept2, "none", Id::KeyMapGps2 },
            { Id::KeyMenuBack, "backspace", Id::KeyMapBack },
            { Id::KeyMenuBack2, "escape", Id::KeyMapBack2 },
            { Id::KeyMenuActionX, "left_shift", Id::KeyMapIcons },
            { Id::KeyMenuActionX2, "none", Id::KeyMapIcons2 },
            { Id::KeyMenuLeft, "left", Id::KeyMapPrevTab },
            { Id::KeyMenuLeft2, "a", Id::KeyMapPrevTab2 },
            { Id::KeyMenuRight, "right", Id::KeyMapNextTab },
            { Id::KeyMenuRight2, "d", Id::KeyMapNextTab2 },
            { Id::PadMenuAccept, nullptr, Id::PadMapGps },
            { Id::PadMenuAccept2, nullptr, Id::PadMapGps2 },
            { Id::PadMenuBack, nullptr, Id::PadMapBack },
            { Id::PadMenuBack2, nullptr, Id::PadMapBack2 },
            { Id::PadMenuActionX, nullptr, Id::PadMapIcons },
            { Id::PadMenuActionX2, nullptr, Id::PadMapIcons2 },
            { Id::PadMenuLeft, nullptr, Id::PadMapPrevTab },
            { Id::PadMenuLeft2, nullptr, Id::PadMapPrevTab2 },
            { Id::PadMenuRight, nullptr, Id::PadMapNextTab },
            { Id::PadMenuRight2, nullptr, Id::PadMapNextTab2 },
        };

        // A v0.2.11 file's menu rows: an untouched one takes this version's
        // default (or no key, if the player uses that key for something else in
        // the menus); a chosen one stays, and goes to the World Map as well.
        void ApplyV211MenuKeys(std::array<std::optional<double>, kCount>& values)
        {
            using game::keys::Context;
            auto usedInMenus = [&](Id self, double key) {
                for (const game::keys::Entry& e : game::keys::kEntries)
                    if (e.context == Context::Menu || e.context == Context::Camera)
                        for (Id id : { e.id, e.id2 })
                            if (id != self && values[size_t(id)] == key)
                                return true;
                return false;
            };
            for (const V211MenuKey& k : kV211MenuKeys)
            {
                std::optional<double>& value = values[size_t(k.id)];
                if (!value)
                    continue;
                const double now = kOptions[size_t(k.id)].defaultValue;
                if (*value != (k.oldDefault ? double(keynames::Code(k.oldDefault)) : now))
                {
                    if (k.map != Id::Count && !values[size_t(k.map)])
                        values[size_t(k.map)] = value;
                }
                else if (*value != now)
                    value = usedInMenus(k.id, now) ? double(keynames::kNone) : now;
            }
        }
    }

    bool Load(const std::filesystem::path& path)
    {
        // Read and parse outside the lock: readers never wait, and writers
        // wait only for the values to be published.
        std::array<std::optional<double>, kCount> fileValues;
        std::array<std::optional<double>, kLegacyPadKeyCount> legacyValues;
        std::array<bool, kKeySlotCount> legacyExplicit{};
        bool hasLegacy = false;
        bool v211Menus = false, splitMenus = false;  // the file has v0.2.11's menu keys, this version's
        std::string text, readError, lastError, lastVersion;
        std::vector<int> notices;
        bool rumbleNote = false, menuHint = false;
        size_t fromFile = 0;
        ReadStatus status = ReadFile(path, text, readError);
        if (status == ReadStatus::Missing)
            fprintf(stderr, "[settings] no %s yet: defaults\n", path.string().c_str());
        else if (status == ReadStatus::Failed)
        {
            fprintf(stderr, "[settings] can't read %s: %s; defaults\n", path.string().c_str(), readError.c_str());
            lastError = std::format("Couldn't read {}: {}. The settings are at their defaults.", path.string(), readError);
        }
        else
        {
            toml::table root;
            std::string error;
            toml::source_position where{};
            if (!ParseTomlTable(text, path, root, error, where))
            {
                // Keep the player's file: the next Save would overwrite it.
                std::filesystem::path bad = path;
                bad += ".bad";
                std::error_code ec;
                std::filesystem::copy_file(path, bad, std::filesystem::copy_options::overwrite_existing, ec);
                fprintf(stderr, "[settings] %s doesn't parse: %s (line %u, column %u); defaults (kept as %s)\n", path.string().c_str(),
                    error.c_str(), unsigned(where.line), unsigned(where.column), ec ? "nothing: the copy failed" : bad.string().c_str());
                lastError = std::format("{} has a mistake at line {}, column {} ({}). The settings are at their defaults; {}.",
                    path.string(), where.line, where.column, error,
                    ec ? "saving them will replace the file" : std::format("the file was kept as {}", bad.string()));
            }
            for (auto&& [tableKey, tableNode] : root)
            {
                const toml::table* table = tableNode.as_table();
                if (!table)
                {
                    fprintf(stderr, "[settings] %s: %s outside a table; ignored\n", path.filename().string().c_str(),
                        std::string(tableKey.str()).c_str());
                    continue;
                }
                for (auto&& [key, node] : *table)
                {
                    std::string name = std::format("{}.{}", tableKey.str(), key.str());
                    if (tableKey.str() == kAppTable && key.str() == kRefreshNoticesKey)
                    {
                        if (auto v = node.as_string())
                            notices = ParseRates(v->get());
                        else
                            fprintf(stderr, "[settings] %s: %s = %s isn't a list of rates; ignored\n", path.filename().string().c_str(), name.c_str(),
                                NodeText(node).c_str());
                        continue;
                    }
                    if (tableKey.str() == kAppTable && key.str() == kRumbleNoteKey)
                    {
                        if (auto v = node.as_boolean())
                            rumbleNote = v->get();
                        else
                            fprintf(stderr, "[settings] %s: %s = %s isn't true or false; ignored\n", path.filename().string().c_str(), name.c_str(),
                                NodeText(node).c_str());
                        continue;
                    }
                    if (tableKey.str() == kAppTable && key.str() == kMenuHintKey)
                    {
                        if (auto v = node.as_boolean())
                            menuHint = v->get();
                        else
                            fprintf(stderr, "[settings] %s: %s = %s isn't true or false; ignored\n", path.filename().string().c_str(), name.c_str(),
                                NodeText(node).c_str());
                        continue;
                    }
                    if (tableKey.str() == kAppTable && key.str() == kLastVersionKey)
                    {
                        if (auto v = node.as_string())
                            lastVersion = v->get();
                        else
                            fprintf(stderr, "[settings] %s: %s = %s isn't a version; ignored\n", path.filename().string().c_str(), name.c_str(),
                                NodeText(node).c_str());
                        continue;
                    }
                    const Option* o = Find(tableKey.str(), key.str());
                    v211Menus |= tableKey.str() == "keys" && key.str() == "menu_zoom_in";
                    splitMenus |= o && o->id == Id::KeyMenuTabPrev;
                    if (!o)
                    {
                        bool matchedAlias = false;
                        bool acceptedAlias = false;
                        for (const LegacyAlias& a : kLegacyAliases)
                        {
                            if (tableKey.str() != a.table || key.str() != a.oldKey)
                                continue;
                            matchedAlias = true;
                            const Option& proto = Info(a.targets[0]);
                            std::string source = std::format("{}: {} = {}", path.filename().string(), name, NodeText(node));
                            if (auto v = Accept(proto, RawFromToml(proto, node), source, true))
                            {
                                acceptedAlias = true;
                                if (a.skipIfDefaultToken && a.table == std::string_view("keys") &&
                                    int(*v) == int(keynames::Code(a.skipIfDefaultToken)))
                                    continue;
                                for (uint8_t idx = 0; idx < a.count; idx++)
                                    if (!fileValues[size_t(a.targets[idx])])
                                        fileValues[size_t(a.targets[idx])] = v;
                            }
                        }
                        if (matchedAlias)
                        {
                            if (acceptedAlias)
                                fromFile++;
                            continue;
                        }
                        if (tableKey.str() == "keys")
                        {
                            if (const int idx = LegacyKeyIndex(key.str()); idx >= 0)
                            {
                                const Option& keyProto = Info(Id::KeyAccelerate);
                                std::string source = std::format("{}: {} = {}", path.filename().string(), name, NodeText(node));
                                if (auto v = Accept(keyProto, RawFromToml(keyProto, node), source, true))
                                {
                                    legacyValues[size_t(idx)] = v;
                                    hasLegacy = true;
                                }
                                continue;
                            }
                        }
                        fprintf(stderr, "[settings] %s: unknown key %s; ignored\n", path.filename().string().c_str(), name.c_str());
                        continue;
                    }
                    std::string source = std::format("{}: {} = {}", path.filename().string(), name, NodeText(node));
                    if (auto v = Accept(*o, RawFromToml(*o, node), source, true))
                    {
                        fileValues[size_t(o->id)] = v;
                        fromFile++;
                    }
                }
            }
            if (v211Menus && !splitMenus)
            {
                ApplyV211MenuKeys(fileValues);
                fprintf(stderr, "[settings] carried over the menu keys from v0.2.11's settings.toml\n");
            }
            if (hasLegacy)
            {
                for (size_t s = 0; s < kKeySlotCount; s++)
                    legacyExplicit[s] = fileValues[kKeySlotFirst + s].has_value();
                ApplyLegacyKeys(1, legacyValues, legacyExplicit, fileValues);
                fprintf(stderr, "[settings] carried over keys from v0.2.8 settings.toml\n");
            }
            if (error.empty())
                fprintf(stderr, "[settings] %s: %zu value%s from the file\n", path.string().c_str(), fromFile, fromFile == 1 ? "" : "s");
        }

        std::vector<Id> changed;
        {
            std::lock_guard lock(s_mutex);
            s_legacyKeysCarried = hasLegacy;
            s_legacyPending.store(hasLegacy, std::memory_order_relaxed);
            s_legacyTypeKnown.store(false, std::memory_order_relaxed);
            s_legacyControlType.store(1, std::memory_order_relaxed);
            s_legacyValues = legacyValues;
            s_legacyExplicitKeys = legacyExplicit;
            for (size_t i = 0; i < kCount; i++)
            {
                double stored = fileValues[i].value_or(Default(i));
                s_stored[i].store(stored, std::memory_order_relaxed);
                s_baseline[i] = stored;
                s_inFile[i] = fileValues[i].has_value();
                ReadEnvLocked(i, true);
                if (RecomputeLocked(i))
                    changed.push_back(Id(i));
            }
            s_frozen = true;
            LoadedPath() = path;
            LastErrorText() = lastError;
            LastVersionText() = lastVersion;
            RefreshNoticesList() = notices;
            s_rumbleNoteShown.store(rumbleNote, std::memory_order_relaxed);
            s_menuHintRecorded.store(menuHint, std::memory_order_relaxed);
            s_fileFound = status != ReadStatus::Missing;
            s_fileLoaded = status == ReadStatus::Ok && lastError.empty();
            detail::g_generation.fetch_add(1, std::memory_order_release);
            detail::g_state.store(2, std::memory_order_release);
        }
        Notify(changed);
        return lastError.empty();
    }

    bool Save()
    {
        std::filesystem::path path;
        {
            std::lock_guard lock(s_mutex);
            path = LoadedPath();
        }
        return Save(path.empty() ? DefaultPath() : path);
    }

    bool Save(const std::filesystem::path& path)
    {
        std::lock_guard saveLock(s_saveMutex);
        std::array<double, kCount> values;
        {
            std::lock_guard lock(s_mutex);
            EnsureInitLocked("settings were saved");
            for (size_t i = 0; i < kCount; i++)
                values[i] = s_stored[i].load(std::memory_order_relaxed);
        }
        bool keepingLegacy = false;
        std::string error = WriteAtomically(path, Serialize(values, &keepingLegacy));
        {
            std::lock_guard lock(s_mutex);
            if (!error.empty())
                LastErrorText() = std::format("Couldn't save the settings: {}.", error);
            else
            {
                LastErrorText().clear();
                std::copy(values.begin(), values.end(), s_baseline);
                if (LoadedPath().empty())
                    LoadedPath() = path;
                if (path == LoadedPath() && !keepingLegacy)
                {
                    std::fill(std::begin(s_inFile), std::end(s_inFile), true);  // a save writes every option
                    s_legacyKeysCarried = false;
                    s_legacyPending.store(false, std::memory_order_relaxed);
                    s_legacyTypeKnown.store(false, std::memory_order_relaxed);
                }
            }
        }
        if (!error.empty())
        {
            fprintf(stderr, "[settings] %s\n", error.c_str());
            return false;
        }
        fprintf(stderr, "[settings] saved %s\n", path.string().c_str());
        return true;
    }

    std::string LastError()
    {
        std::lock_guard lock(s_mutex);
        return LastErrorText();
    }

    std::string LastVersion()
    {
        std::lock_guard lock(s_mutex);
        return LastVersionText();
    }

    bool MigrateShadowResolution()
    {
        const std::string last = LastVersion();
        if (last.empty() || version::Compare(last, "0.2.4") >= 0 || GetStoredValue(Id::ShadowResolutionVersion) >= 1 ||
            GetStoredValue(Id::ShadowResolution) != 2)
            return false;
        Set(Id::ShadowResolution, kShadowResolutionAuto);
        Set(Id::ShadowResolutionVersion, 1);
        // At once: the launch records its version next, and a run that ended
        // before its own save would leave the 1x in a file that no longer
        // reads as one from before 0.2.4.
        const bool saved = Save();
        fprintf(stderr, "[settings] Shadow Resolution 1x from v%s (the default before v0.2.4) is now Auto, once%s\n", last.c_str(),
            saved ? "" : ": not saved, so it may be asked again");
        return true;
    }

    bool HasPendingLegacyKeys()
    {
        return s_legacyPending.load(std::memory_order_relaxed);
    }

    int LegacyKeysControlType()
    {
        return s_legacyControlType.load(std::memory_order_relaxed);
    }

    bool CarryLegacyKeysForControlType(int controlType)
    {
        if (!s_legacyPending.load(std::memory_order_relaxed))
            return false;
        const int t = game::keys::NormalizeControlType(controlType);
        std::vector<Id> changed;
        {
            std::lock_guard lock(s_mutex);
            if (!s_legacyPending.load(std::memory_order_relaxed))
                return false;
            s_legacyTypeKnown.store(true, std::memory_order_relaxed);
            if (t == s_legacyControlType.load(std::memory_order_relaxed))
                return false;
            std::array<std::optional<double>, kCount> target{};
            for (size_t s = 0; s < kKeySlotCount; s++)
            {
                const size_t i = kKeySlotFirst + s;
                if (s_legacyExplicitKeys[s])
                    target[i] = s_stored[i].load(std::memory_order_relaxed);
            }
            ApplyLegacyKeys(t, s_legacyValues, s_legacyExplicitKeys, target);
            for (size_t s = 0; s < kKeySlotCount; s++)
            {
                const size_t i = kKeySlotFirst + s;
                if (s_legacyExplicitKeys[s])
                    continue;
                const double val = target[i].value_or(Default(i));
                if (s_stored[i].load(std::memory_order_relaxed) != val)
                    s_stored[i].store(val, std::memory_order_relaxed);
                if (RecomputeLocked(i))
                    changed.push_back(Id(i));
            }
            s_legacyControlType.store(t, std::memory_order_relaxed);
            s_legacyKeysCarried = true;
            detail::g_generation.fetch_add(1, std::memory_order_release);
            fprintf(stderr, "[settings] re-applied legacy v0.2.8 [keys] for Control Type %d\n", t);
        }
        Notify(changed);
        return true;
    }

    bool ConfirmLegacyControlType(int controlType)
    {
        if (!s_legacyPending.load(std::memory_order_relaxed))
            return false;
        const bool wasKnown = s_legacyTypeKnown.exchange(true, std::memory_order_relaxed);
        return CarryLegacyKeysForControlType(controlType) || !wasKnown;
    }

    bool MigrateLegacyKeys()
    {
        {
            std::lock_guard lock(s_mutex);
            if (!s_legacyKeysCarried)
                return false;
            s_legacyTypeKnown.store(true, std::memory_order_relaxed);
        }
        const bool saved = Save();
        fprintf(stderr, "[settings] legacy v0.2.8 [keys] saved in operation format%s\n",
            saved ? "" : " (save failed; will retry on next launch)");
        return saved;
    }

    bool FileFound()
    {
        std::lock_guard lock(s_mutex);
        return s_fileFound;
    }

    bool RecordVersion(std::string_view version)
    {
        std::lock_guard saveLock(s_saveMutex);
        std::filesystem::path path;
        {
            std::lock_guard lock(s_mutex);
            if (LastVersionText() == version)
                return true;
            // A file that didn't load is the player's to fix (it was kept
            // as .bad): rewriting it now would lose it before they can.
            if (s_fileFound && !s_fileLoaded)
            {
                fprintf(stderr, "[settings] the version isn't recorded: settings.toml didn't load\n");
                return false;
            }
            path = LoadedPath().empty() ? DefaultPath() : LoadedPath();
        }
        // Only the [app] table changes: the options stay as the file has
        // them, so one the player never set keeps following its default (a
        // full Save writes every option's value).
        std::string text, error;
        ReadStatus status = ReadFile(path, text, error);
        if (status == ReadStatus::Failed)
        {
            fprintf(stderr, "[settings] the version isn't recorded: can't read %s: %s\n", path.string().c_str(), error.c_str());
            return false;
        }
        if (status == ReadStatus::Missing)
            text = "# SpeedBreaker settings. The settings menu writes every option here when one\n"
                   "# changes; until then each one keeps its default.\n";
        std::string recorded(version);
        std::vector<int> notices;
        {
            std::lock_guard lock(s_mutex);
            notices = RefreshNoticesList();
        }
        if (std::string failed = WriteAtomically(path, WithoutAppTable(text) + AppTable(recorded, notices)); !failed.empty())
        {
            fprintf(stderr, "[settings] the version isn't recorded: %s\n", failed.c_str());
            return false;
        }
        std::lock_guard lock(s_mutex);
        LastVersionText() = recorded;
        s_fileFound = s_fileLoaded = true;
        if (LoadedPath().empty())
            LoadedPath() = path;
        return true;
    }

    bool RefreshNoticeShown(int hz)
    {
        std::lock_guard lock(s_mutex);
        const std::vector<int>& list = RefreshNoticesList();
        return std::find(list.begin(), list.end(), hz) != list.end();
    }

    bool RecordRefreshNotice(int hz)
    {
        std::lock_guard saveLock(s_saveMutex);
        std::filesystem::path path;
        std::string lastVersion;
        std::vector<int> notices;
        {
            std::lock_guard lock(s_mutex);
            notices = RefreshNoticesList();
            if (std::find(notices.begin(), notices.end(), hz) != notices.end())
                return true;
            notices.push_back(hz);
            RefreshNoticesList() = notices;  // this run doesn't show it again, saved or not
            if (s_fileFound && !s_fileLoaded)
            {
                fprintf(stderr, "[settings] the refresh notice's %d Hz isn't recorded: settings.toml didn't load\n", hz);
                return false;
            }
            path = LoadedPath().empty() ? DefaultPath() : LoadedPath();
            lastVersion = LastVersionText();
        }
        // Only the [app] table changes, as for RecordVersion.
        std::string text, error;
        ReadStatus status = ReadFile(path, text, error);
        if (status == ReadStatus::Failed)
        {
            fprintf(stderr, "[settings] the refresh notice's %d Hz isn't recorded: can't read %s: %s\n", hz, path.string().c_str(),
                error.c_str());
            return false;
        }
        if (status == ReadStatus::Missing)
            text = "# SpeedBreaker settings. The settings menu writes every option here when one\n"
                   "# changes; until then each one keeps its default.\n";
        if (std::string failed = WriteAtomically(path, WithoutAppTable(text) + AppTable(lastVersion, notices)); !failed.empty())
        {
            fprintf(stderr, "[settings] the refresh notice's %d Hz isn't recorded: %s\n", hz, failed.c_str());
            return false;
        }
        std::lock_guard lock(s_mutex);
        s_fileFound = s_fileLoaded = true;
        if (LoadedPath().empty())
            LoadedPath() = path;
        return true;
    }

    bool RumbleNoteShown()
    {
        return s_rumbleNoteShown.load(std::memory_order_relaxed);
    }

    bool RecordRumbleNote()
    {
        std::lock_guard saveLock(s_saveMutex);
        std::filesystem::path path;
        std::string lastVersion;
        std::vector<int> notices;
        {
            std::lock_guard lock(s_mutex);
            if (s_rumbleNoteShown.exchange(true, std::memory_order_relaxed))
                return true;  // this run doesn't show it again, saved or not
            if (s_fileFound && !s_fileLoaded)
            {
                fprintf(stderr, "[settings] the rumble note isn't recorded: settings.toml didn't load\n");
                return false;
            }
            path = LoadedPath().empty() ? DefaultPath() : LoadedPath();
            lastVersion = LastVersionText();
            notices = RefreshNoticesList();
        }
        // Only the [app] table changes, as for RecordVersion.
        std::string text, error;
        ReadStatus status = ReadFile(path, text, error);
        if (status == ReadStatus::Failed)
        {
            fprintf(stderr, "[settings] the rumble note isn't recorded: can't read %s: %s\n", path.string().c_str(), error.c_str());
            return false;
        }
        if (status == ReadStatus::Missing)
            text = "# SpeedBreaker settings. The settings menu writes every option here when one\n"
                   "# changes; until then each one keeps its default.\n";
        if (std::string failed = WriteAtomically(path, WithoutAppTable(text) + AppTable(lastVersion, notices)); !failed.empty())
        {
            fprintf(stderr, "[settings] the rumble note isn't recorded: %s\n", failed.c_str());
            return false;
        }
        std::lock_guard lock(s_mutex);
        s_fileFound = s_fileLoaded = true;
        if (LoadedPath().empty())
            LoadedPath() = path;
        return true;
    }

    bool MenuHintRecorded()
    {
        return s_menuHintRecorded.load(std::memory_order_relaxed);
    }

    bool RecordMenuHint()
    {
        std::lock_guard saveLock(s_saveMutex);
        std::filesystem::path path;
        std::string lastVersion;
        std::vector<int> notices;
        {
            std::lock_guard lock(s_mutex);
            if (s_menuHintRecorded.exchange(true, std::memory_order_relaxed))
                return true;  // this run doesn't show it again, saved or not
            if (s_fileFound && !s_fileLoaded)
            {
                fprintf(stderr, "[settings] the menu hint isn't recorded: settings.toml didn't load\n");
                return false;
            }
            path = LoadedPath().empty() ? DefaultPath() : LoadedPath();
            lastVersion = LastVersionText();
            notices = RefreshNoticesList();
        }
        // Only the [app] table changes, as for RecordVersion.
        std::string text, error;
        ReadStatus status = ReadFile(path, text, error);
        if (status == ReadStatus::Failed)
        {
            fprintf(stderr, "[settings] the menu hint isn't recorded: can't read %s: %s\n", path.string().c_str(), error.c_str());
            return false;
        }
        if (status == ReadStatus::Missing)
            text = "# SpeedBreaker settings. The settings menu writes every option here when one\n"
                   "# changes; until then each one keeps its default.\n";
        if (std::string failed = WriteAtomically(path, WithoutAppTable(text) + AppTable(lastVersion, notices)); !failed.empty())
        {
            fprintf(stderr, "[settings] the menu hint isn't recorded: %s\n", failed.c_str());
            return false;
        }
        std::lock_guard lock(s_mutex);
        s_fileFound = s_fileLoaded = true;
        if (LoadedPath().empty())
            LoadedPath() = path;
        return true;
    }
}

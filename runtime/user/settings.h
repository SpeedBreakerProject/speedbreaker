// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Player settings: settings.toml in GetUserPath(), edited by the in-game
// menu and read by the systems that follow them.
//
//   - One table (Options()) describes every option: its TOML key, type,
//     default and range, menu category, label and description, the
//     environment variable that overrides it, and whether a change applies
//     live or after a restart. The menu iterates it.
//   - Reads are lock-free from any thread (an acquire and a relaxed load,
//     inlined), so per-frame and per-draw code reads settings where it uses
//     them instead of caching them in statics. Writes (the menu, Load) are
//     serialised. Nothing may read a setting from a static initializer:
//     that runs before main() calls Load(), so it would miss the file (it
//     gets the environment and defaults, with a warning in the log).
//   - An environment variable (NFSMW_AA=0, ...) wins over the file for that
//     run and is never written back; EnvOverride() tells the menu. Key
//     options have none.
//   - A Restart option keeps its launch value for the whole run. Its
//     consumers read it once (the window's size), so a change mid-run would
//     reach only part of them. The menu edits the stored value and shows
//     RestartPending(). Every option the menu shows is Live: Internal
//     Resolution and Mipmaps rebuild what depends on them between two frames
//     (gpu/renderer's ApplyLiveSettings).
//   - Save() writes a temporary file, syncs it and renames it over
//     settings.toml: a crash or a full disk leaves the previous file whole.
#pragma once
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <span>
#include <string>
#include <string_view>

namespace settings
{
    // Every option, grouped by menu category in menu order.
    enum class Id : uint16_t
    {
        // Display, Graphics (the [video] table)
        Fullscreen,
        VSync,
        FrameRate,
        SmoothMotion,  // HFR (game/hfr.h): shown where the display can show it (video::HfrOffered)
        PresentScale,  // shown on iOS only
        AntiAliasing,
        Scaling,
        AspectRatio,
        Brightness,    // the game's picture (video/display_tone.h)
        DisplayGamma,  // the 360's display gamma ramp (video/display_gamma.h)
        CoolerColors,  // cooler color balance with less yellow (video/display_tone.h)
        Hdr,           // extended dynamic range output (macOS; video/hdr_output.h)
        HdrFormat,     // how HDR is encoded: Auto, Extended Linear, HDR10 (PQ)
        HdrStrength,   // brightest highlight over SDR white: 2x, 3x, or 4x
        HdrPaperWhite, // HDR10's SDR white in nits: Auto (0), 100, 200, 300, 400
        Sharpening,
        Anisotropy,
        Mipmaps,
        InternalResolution,
        ShadowResolution,
        ShadowEdges,     // the sun shadow's edges: Smooth (PCF) or Classic (gpu/shadow_auto.h ShadowEdgesSmooth)
        SharpUi,         // Sharper UI: the front end's magnified art reconstructed (gpu/sharp_ui.h)
        MovieUpscaling,  // how movies are enlarged while they play at 1x or below (video/upscale.h MoviePass)
        MotionBlur,    // the game's blur pass (gpu/renderer's ShaderOverride): Original, Off or Per-object
        MotionBlurShutter,
        WindowWidth,   // hidden: the window's size, remembered between runs
        WindowHeight,  // hidden
        // Hidden: 1 once MigrateShadowResolution turned a pre-v0.2.4 file's
        // Shadow Resolution 1x into Auto (0 in every other file).
        ShadowResolutionVersion,
        // Audio
        MasterVolume,
        Mute,
        MuteInBackground,
        Speakers71,  // 7.1 Speakers: the surrounds on both pairs of a 7.1 output (apu/speaker_layout.h)
        // Input
        StickDeadzone,
        TriggerDeadzone,
        Vibration,
        VibrationStrength,  // hid/input.cpp: both motors scaled; inactive while Vibration is off
        // Wheel (the [wheel] table): a USB steering wheel as the pad
        // (hid/wheel_map.h). The page shows itself only while one is
        // connected; the four axis options are hidden, and hold what
        // Settings > Wheel > Calibrate assigned (-1: work it out from the
        // device).
        Wheel,
        SteeringRange,
        InvertSteering,
        SteeringDeadzone,
        SteeringResponse,
        ForceFeedback,
        CenteringForce,
        WheelSteerAxis,     // hidden
        WheelThrottleAxis,  // hidden
        WheelBrakeAxis,     // hidden
        WheelClutchAxis,    // hidden
        // Each pedal's two ends, as Calibrate measured them: where it rests
        // and where it reads fully pressed (hidden; equal values: not
        // measured, and the wheel's model or its axis is used instead).
        ThrottleRest, ThrottleFull,
        BrakeRest, BrakeFull,
        ClutchRest, ClutchFull,
        // The wheel's own two ends, as Calibrate measured them at full lock
        // each way (hidden; equal values: not measured). Between them they
        // give the centre, how far it turns each way, and which way round
        // it is.
        SteerLeft, SteerRight,
        // The joystick button Calibrate gave each pad control, in
        // hid/wheel_map.h's Control order (hidden; -1: none of the
        // player's doing, so the wheel's model decides).
        ButtonA, ButtonB, ButtonX, ButtonY,
        ButtonLB, ButtonRB, ButtonBack, ButtonStart,
        ButtonLS, ButtonRS, ButtonShiftUp, ButtonShiftDown,
        // Which steering this file's Wheel settings were made with (hidden):
        // 0, builds before the game's own deadzone was stepped over (a file
        // from them, or none yet); 1 since. hid/wheel.cpp brings a Steering
        // Response set against that deadzone back to 1.00 once.
        WheelSettingsVersion,
        // Controls (the [keys] table): the two keyboard keys per game operation
        // (game/controller_keys.h's Operation order), as key codes
        // (user/key_names.h); the second of a pair is always the first's id + 1.
        // Driving operations
        KeyAccelerate, KeyAccelerate2,
        KeyBrake, KeyBrake2,
        KeySteerLeft, KeySteerLeft2,
        KeySteerRight, KeySteerRight2,
        KeyEbrake, KeyEbrake2,
        KeyNitrous, KeyNitrous2,
        KeySpeedbreaker, KeySpeedbreaker2,
        KeyShiftUp, KeyShiftUp2,
        KeyShiftDown, KeyShiftDown2,
        KeyCamera, KeyCamera2,
        KeyLookBack, KeyLookBack2,
        KeyReset, KeyReset2,
        // HUD operations
        KeyPause, KeyPause2,
        KeyEngage, KeyEngage2,
        KeyWorldMap, KeyWorldMap2,
        KeySms, KeySms2,
        KeyBlacklist, KeyBlacklist2,
        KeyNextSong, KeyNextSong2,
        KeySkipCutscene, KeySkipCutscene2,
        // Menu & Shop operations
        KeyMenuUp, KeyMenuUp2,
        KeyMenuDown, KeyMenuDown2,
        KeyMenuLeft, KeyMenuLeft2,
        KeyMenuRight, KeyMenuRight2,
        KeyMenuAccept, KeyMenuAccept2,
        KeyMenuBack, KeyMenuBack2,
        KeyMenuStart, KeyMenuStart2,
        KeyMenuTabPrev, KeyMenuTabPrev2,
        KeyMenuTabNext, KeyMenuTabNext2,
        KeyMenuPrevTab, KeyMenuPrevTab2,
        KeyMenuNextTab, KeyMenuNextTab2,
        KeyMenuActionX, KeyMenuActionX2,
        KeyMenuOptionY, KeyMenuOptionY2,
        KeyMenuTrax, KeyMenuTrax2,
        KeyMenuExtraRS, KeyMenuExtraRS2,
        // Garage & Showcase Car Camera
        KeyCarCamUp, KeyCarCamUp2,
        KeyCarCamDown, KeyCarCamDown2,
        KeyCarCamLeft, KeyCarCamLeft2,
        KeyCarCamRight, KeyCarCamRight2,
        // Car Showcase Zoom
        KeyShowcaseZoomIn, KeyShowcaseZoomIn2,
        KeyShowcaseZoomOut, KeyShowcaseZoomOut2,
        // World Map
        KeyMapCursorUp, KeyMapCursorUp2,
        KeyMapCursorDown, KeyMapCursorDown2,
        KeyMapCursorLeft, KeyMapCursorLeft2,
        KeyMapCursorRight, KeyMapCursorRight2,
        KeyMapPrevTab, KeyMapPrevTab2,
        KeyMapNextTab, KeyMapNextTab2,
        KeyMapZoomIn, KeyMapZoomIn2,
        KeyMapZoomOut, KeyMapZoomOut2,
        KeyMapGps, KeyMapGps2,
        KeyMapIcons, KeyMapIcons2,
        KeyMapBack, KeyMapBack2,
        // Controls > Controller (the [controller] table):
        //   - GitHub #27 Driving/HUD primaries (15 slots in controller_layout.h Action order),
        //   - optional secondary controller bindings for #27 actions (PadGas2..PadBlacklist2)
        //     and non-#27 Driving/HUD, Menus & Shops, Garage & Showcase, and World Map operations,
        //   - optional primary controller overrides for non-#27 operations ("default" = Control Type).
        PadGas, PadBrake, PadEbrake, PadNitrous, PadSpeedbreaker, PadShiftUp, PadShiftDown,
        PadCamera, PadLookBack, PadLookBack2, PadReset, PadEngage, PadWorldMap, PadSms, PadBlacklist,
        PadGas2, PadBrake2, PadEbrake2, PadNitrous2, PadSpeedbreaker2, PadShiftUp2, PadShiftDown2,
        PadCamera2, PadReset2, PadEngage2, PadWorldMap2, PadSms2, PadBlacklist2,
        PadSteerLeft2, PadSteerRight2, PadPause2, PadNextSong2, PadSkipCutscene2,
        PadMenuUp2, PadMenuDown2, PadMenuLeft2, PadMenuRight2,
        PadMenuAccept2, PadMenuBack2, PadMenuStart2,
        PadMenuTabPrev2, PadMenuTabNext2, PadMenuPrevTab2, PadMenuNextTab2,
        PadMenuActionX2, PadMenuOptionY2, PadMenuTrax2, PadMenuExtraRS2,
        PadCarCamUp2, PadCarCamDown2, PadCarCamLeft2, PadCarCamRight2,
        PadShowcaseZoomIn2, PadShowcaseZoomOut2,
        PadMapCursorUp2, PadMapCursorDown2, PadMapCursorLeft2, PadMapCursorRight2,
        PadMapPrevTab2, PadMapNextTab2, PadMapZoomIn2, PadMapZoomOut2,
        PadMapGps2, PadMapIcons2, PadMapBack2,
        PadSteerLeft, PadSteerRight, PadPause, PadNextSong, PadSkipCutscene,
        PadMenuUp, PadMenuDown, PadMenuLeft, PadMenuRight,
        PadMenuAccept, PadMenuBack, PadMenuStart,
        PadMenuTabPrev, PadMenuTabNext, PadMenuPrevTab, PadMenuNextTab,
        PadMenuActionX, PadMenuOptionY, PadMenuTrax, PadMenuExtraRS,
        PadCarCamUp, PadCarCamDown, PadCarCamLeft, PadCarCamRight,
        PadShowcaseZoomIn, PadShowcaseZoomOut,
        PadMapCursorUp, PadMapCursorDown, PadMapCursorLeft, PadMapCursorRight,
        PadMapPrevTab, PadMapNextTab, PadMapZoomIn, PadMapZoomOut,
        PadMapGps, PadMapIcons, PadMapBack,
        // Fixes (the [fixes] table): game/fixes.cpp
        FixTimebug,
        FixStuckWeather,
        FixBustedScenes,
        FixLeaderboardRefresh,
        FixCopSpoilerDamage,
        FixPursuitCrashes,
        FixSpeedCameraSigns,
        FixBusDepotGlass,
        IntroVideos,
        InGameTraxSkip,
        PercentComplete1Lap,
        MainMenuQuit,
        HideXboxLiveEntry,
        HideEsrbDisclaimer,
        MirrorInChaseCams,
        TipsOnLoadscreens,
        Subtitles,
        // Mods (the [mods] table): game/mods.cpp
        GamepadPrompts,
        HdHudMod,
        // Advanced
        AsyncShaders,
        PerformanceOverlay,
        UpdateCheck,  // Check for Updates at Startup (update/updater.h); the menu shows it after Check for Updates
        // Game (the [game] table)
        GameLanguage,  // game/language.cpp: the game's language, game::language's ids (English = 0)
        BlackEdition,  // game/black_edition.h: the disc's Black Edition content (GitHub #100); at launch
        // How much of the AI's catch-up the races keep (game/catch_up.h): 1 the
        // game's own weights, 0.5 half of the help and the lift. Live: read
        // where the weight is used.
        CatchUp,
        // Achievements (the [achievements] table): game/achievements.h
        AchievementNotifications,
        AchievementSound,
        Count
    };
    constexpr size_t kCount = size_t(Id::Count);

    // Key: a key code of user/key_names.h (0: no key), saved by its name
    // there ("w", "left_shift", "none"); the menu takes it from a key press.
    enum class Type : uint8_t { Bool, Int, Float, Enum, Key };
    enum class Category : uint8_t
    {
        Display, Graphics, Audio, Input, Wheel, Controls,
        Game, Achievements, Fixes, Mods, Advanced, Count
    };
    enum class Apply : uint8_t { Live, Restart };

    // Values of the enum options (GetInt returns them).
    // Upscaling: FSR 1 is used only where the picture is enlarged; frames
    // shown at their size or smaller take the bicubic pass
    // (video/upscale.h, whose Mode has the same values).
    enum class ScalingMode : int32_t { Bicubic = 0, Linear = 1, Fsr1 = 2 };
    // Frame Rate: 60, 30, or Auto (video/frame_rate.h: 60, or 30 while the
    // device is hot or can't hold 60).
    constexpr int32_t kFrameRateAuto = 0;
    // Internal resolution: the multiple of 720p it renders at, in half steps
    // (2: 1x, 3: 1.5x = 1080p, 4: 2x, 6: 3x; and 1: 0.75x, gpu::
    // AxisFromSetting; only the tokens "1x", "1.5x"...
    // are saved, so the numbers are free to change); Auto picks it from the
    // screen area the picture covers (see renderer).
    constexpr int32_t kResolutionAuto = 0;
    // Shadow Resolution: the independent scale of the 1600x1600 sun shadow map,
    // in half steps (2: 1x, 3: 1.5x, 4: 2x); Auto (the default since v0.2.4,
    // GitHub #90) is 2x while the scene renders at 2x or more, else 1x
    // (gpu/shadow_auto.h).
    constexpr int32_t kShadowResolutionAuto = 0;
    constexpr int32_t kShadowResolutionDefault = kShadowResolutionAuto;
    // Shadow Edges (GitHub #90): Smooth weights each sun shadow test across
    // the map's texels (PCF: gpu/shader_translator.h), Classic tests as the
    // 360 did; Auto is Classic on a Steam Deck, Smooth everywhere else
    // (gpu/shadow_auto.h).
    enum class ShadowEdgesMode : int32_t { Auto = 0, Smooth = 1, Classic = 2 };
    // Motion Blur: the game's own (1), none (0), or the per-object blur from motion vectors (2).
    constexpr int32_t kMotionBlurOriginal = 1;
    constexpr int32_t kMotionBlurOff = 0;
    constexpr int32_t kMotionBlurPerObject = 2;
    constexpr int32_t kMotionBlurShutterShort = 0;
    constexpr int32_t kMotionBlurShutterLong = 1;
    // Auto: a screen of another shape is filled (video/picture_fit), the HUD
    // kept in a centred 16:9 block: a wider one with a wider view (Hor+), a
    // narrower one (16:10: the Steam Deck, 1280x800 Macs; 3:2, 4:3) with a
    // taller view (Vert+, down to 4:3). Only a screen within 1% of 16:9 keeps
    // the 16:9 frame (video::kTallMinStretch). Widescreen: 16:9 with bars.
    enum class AspectMode : int32_t { Auto = 0, Widescreen = 1 };
    // Movie Upscaling (video/upscale.h): Original is the Upscaling setting's
    // pass, as before; Sharper is FSR 1's EASU with a light RCAS where FSR 1
    // is offered, a clamped Lanczos where it isn't (iPhone, iPad).
    enum class MovieUpscalingMode : int32_t { Original = 0, Sharper = 1 };
    // Intro Videos (game/fixes.cpp): which videos play before the title screen.
    enum class IntroVideos : int32_t
    {
        Original = 0, EaLogoOnly = 1, SkipEaHd = 2, SkipAll = 3
    };
    // Gamepad Prompts (game/mods.cpp): the original icons, or an HD set
    // (<user data>/mods/button_packs/<set>).
    enum class GamepadPrompts : int32_t
    {
        Original = 0,
        Xbox360 = 1,
        XboxOne = 2,
        Ps3 = 3,
        Ps4 = 4,
        Switch = 5,
    };
    // Subtitles (game/fixes.cpp): Auto = stock behavior,
    // Force On = every movie, Force Off = tutorials only.
    enum class Subtitles : int32_t { Auto = 0, ForceOn = 1, ForceOff = 2 };
    // Mirror in Chase Cams (game/fixes.cpp): Shown = the Xbox 360's mirror in
    // every camera; Hidden = none in the two chase cameras.
    enum class MirrorInChaseCams : int32_t { Shown = 0, Hidden = 1 };
    enum class TipsOnLoadscreens : int32_t { Shown = 0, Hidden = 1 };
    // Anisotropy: 1 (off), 2, 4, 8, 16, or one of these.
    constexpr int32_t kAnisotropyAuto = 0;   // 16x on a discrete GPU or an M-series iPad, 4x on other integrated ones
    constexpr int32_t kAnisotropyGame = -1;  // each texture's own setting, as on the 360

    struct EnumEntry
    {
        int32_t value;
        const char* token;  // in settings.toml and the environment variable
        const char* label;  // in the menu
    };

    struct Option
    {
        Id id;
        Category category;
        Type type;
        Apply apply;
        bool hidden = false;      // saved, but not shown in the menu
        const char* table;        // settings.toml table, e.g. "video"
        const char* key;          // key in that table, e.g. "anti_aliasing"
        const char* label;        // menu label
        const char* description;  // one-line menu help
        const char* env;          // the environment variable that overrides it; nullptr: none (Key options)
        int envField = 0;         // 0: the whole variable; n: its n-th 'x'-separated field (NFSMW_WINDOW=WxH)
        double defaultValue;      // Bool: 0 or 1; Enum: an entry's value
        // Int and Float: the range and the menu's step. Enum: the range a
        // number in the file or the environment is clamped to before it
        // takes the entry at or below it (NFSMW_ANISOTROPY=12 is 8x); 0, 0:
        // tokens only.
        double min = 0, max = 0, step = 0;
        const char* unit = nullptr;              // FormatValue suffix; "%" on a Float shows value x 100
        std::span<const EnumEntry> entries = {};  // Enum only
    };

    enum class SetResult : uint8_t
    {
        Applied,     // in effect now
        Deferred,    // stored; takes effect at the next launch (a Restart option)
        Overridden,  // stored; this run keeps the environment variable's value
        Unchanged,   // it already had that value
        Invalid,     // not a value of this option (NaN, not an enum value)
    };

    // The option table, in Id order.
    std::span<const Option> Options();
    // Every option, in the order the settings menu shows a page's rows: Id
    // order, except that Internal Resolution heads the Graphics page (the
    // setting players look for first there). The menu's order only: the
    // file keeps Id order (Save), with the same keys.
    std::span<const Id> MenuOrder();
    const Option& Info(Id id);
    const Option* Find(std::string_view table, std::string_view key);
    const char* CategoryName(Category category);

    namespace detail
    {
        // 0: untouched, 1: environment and defaults applied (read before
        // Load), 2: loaded.
        extern std::atomic<uint8_t> g_state;
        extern std::atomic<double> g_effective[kCount];
        extern std::atomic<uint64_t> g_generation;
        void InitBeforeLoad(Id first);
    }

    // The value in effect for this run: the environment's if it overrides
    // the option, else the stored one (a Restart option: as at launch).
    // Any thread; lock-free.
    inline double GetValue(Id id)
    {
        if (detail::g_state.load(std::memory_order_acquire) == 0) [[unlikely]]
            detail::InitBeforeLoad(id);
        return detail::g_effective[size_t(id)].load(std::memory_order_relaxed);
    }
    inline bool GetBool(Id id) { return GetValue(id) != 0.0; }
    inline int32_t GetInt(Id id) { return int32_t(GetValue(id)); }  // Int, Enum (the entry's value), Bool (0/1)
    inline float GetFloat(Id id) { return float(GetValue(id)); }

    // Bumped by every change of any option's stored or effective value
    // (Set, Reset, Load). A consumer that caches settings compares it once
    // a frame and re-reads when it moved.
    inline uint64_t Generation() { return detail::g_generation.load(std::memory_order_acquire); }

    // What the menu edits and Save() writes. Differs from GetValue() while
    // the environment overrides the option or a Restart option waits for a
    // restart.
    double GetStoredValue(Id id);
    bool IsDefault(Id id);  // stored value == default

    // Main thread: `value` is the option's default on this device instead of
    // the table's (Frame Rate's Auto on an iPhone): what a settings.toml
    // without the option gives, and what Reset and IsDefault use. Logged,
    // with `why`. A settings.toml that a save wrote holds every option, so
    // it keeps the value it has. Before Load(), or after it for a GPU's
    // defaults (its device exists only once the window does): then an
    // option the file didn't hold, unchanged since and applied live, takes
    // the new default at once (listeners are told; not a change to save).
    void SetDeviceDefault(Id id, double value, std::string_view why);
    // The option's default on this device: the table's, or SetDeviceDefault's.
    double DefaultValue(Id id);
    // The environment variable's name while it overrides this option for
    // this run; nullptr otherwise.
    const char* EnvOverride(Id id);
    // A Restart option whose stored value differs from the running one, or
    // one that is on (non-zero) while SetModWaiting holds for it.
    bool RestartPending(Id id);
    // Mod files for this option changed on disk since start (downloaded, or
    // an update is waiting): used after a restart (mods/mods.h).
    void SetModWaiting(Id id, bool waiting);
    // RestartPending for any option the menu shows. Hidden ones don't count:
    // the presenter stores the window's size on every resize, which isn't a
    // reason to ask the player to restart.
    bool AnyRestartPending();
    // Some stored value differs from what the last Load read or Save wrote
    // (changing an option and back again isn't dirty).
    bool Dirty();

    // Store a value (normalised: Bool to 0/1, Int rounded and clamped, Float
    // clamped and rounded to 1e-4, Enum an entry's value) and apply it if it
    // can be. Any thread. Listeners run on the calling thread afterwards.
    SetResult Set(Id id, double value);
    SetResult Reset(Id id);  // to the default
    void ResetAll();         // every option, hidden ones included

    // The value a left/right press (delta -1/+1) moves to from `value`:
    // Bool toggles, Enum takes the next or previous entry, Int and Float
    // move by step on the step grid, clamped. From a value between grid
    // points (a hand edit: 58%) a press goes to the next point that way (60%
    // or 55%). Any input gives a value of the option (NaN: the default). It
    // doesn't Set anything.
    double StepValue(Id id, double value, int delta);
    // For the menu: "On", "Bicubic", "85%", "8%", "0.30", "1280 px". Numbers
    // are shown clamped to the option's range; NaN or a non-entry is "?".
    std::string FormatValue(Id id, double value);

    // Called with an option's id after its effective value changes, on the
    // thread that changed it (the menu's, or Load's), outside the settings
    // lock (a listener may read or Set). Keep it short; hand thread-bound
    // work (SDL window calls) to the owning thread, or have that thread poll
    // Generation() instead. Unsubscribe doesn't wait for a call already
    // under way on another thread.
    using Listener = std::function<void(Id)>;
    uint32_t Subscribe(Listener listener);
    void Unsubscribe(uint32_t handle);

    // GetUserPath() / "settings.toml".
    std::filesystem::path DefaultPath();
    // Reads the file (missing: defaults), then the environment. Unknown keys
    // and unusable values are skipped with a log line; out-of-range values
    // are clamped. A file that doesn't parse is copied to settings.toml.bad
    // and every option starts at its default. Something that isn't a regular
    // file (a FIFO would block the launch) or is over 1 MiB (the real one is
    // ~3 KB) is refused the same way, without the copy. Restart options take
    // their running values from the first Load; a later Load (a reload)
    // replaces unsaved changes. Returns false only when the file exists but
    // couldn't be read or parsed (LastError() says why).
    bool Load();
    bool Load(const std::filesystem::path& path);
    // Writes every option's stored value (never an environment override) to
    // the path last loaded, or DefaultPath(). Creates the directory. Through
    // a symlinked settings.toml it replaces the file the link points at.
    // Atomic, also against another instance of the game saving at the same
    // moment (each process writes its own temporary file). Takes a few
    // milliseconds (a full flush to disk): on menu close or exit, not per
    // frame.
    bool Save();
    bool Save(const std::filesystem::path& path);

    // Why the last Load() or Save() failed, for the menu to show the player:
    // "" after one that succeeded (a missing file is a success). Values
    // skipped one by one aren't failures; they're only in the log.
    std::string LastError();

    // The game's own record in settings.toml, beside the options: [app]
    // last_version, the SpeedBreaker version that ran last
    // (user/version_check.h). "" when the file has none (a new player, or a
    // build from before versions were recorded).
    std::string LastVersion();
    // Once, after Load and before the launch records its version (GitHub
    // #90): a file whose last_version is before 0.2.4 and that holds Shadow
    // Resolution 1x, the default before Auto (a save writes every option, so
    // the old default reads as a choice), takes Auto, is marked with the
    // hidden ShadowResolutionVersion 1 and is saved at once. 1.5x and 2x,
    // files at 0.2.4 or later, files without a version and a marked file
    // are left as they are, so a 1x chosen since stays 1x. True when it
    // changed the file's value (logged).
    bool MigrateShadowResolution();
    // Load-time legacy v0.2.8 [keys] carryover across Control Types 1-10:
    // HasPendingLegacyKeys() stays true while a v0.2.8 file's legacy keys have
    // not yet been overwritten by a manual edit or Save(); when the game
    // observes the loaded save's Control Type (1-10),
    // CarryLegacyKeysForControlType() re-maps them cleanly for that type, and
    // MigrateLegacyKeys() / Save() persists the new format once.
    bool HasPendingLegacyKeys();
    int LegacyKeysControlType();
    bool CarryLegacyKeysForControlType(int controlType);
    bool ConfirmLegacyControlType(int controlType);
    bool MigrateLegacyKeys();
    bool FileFound();
    // Main thread, after Load(): records `version` as the one that ran last,
    // in memory and in the file. Only the [app] table is rewritten (atomic,
    // like Save): the options stay as the file has them, so a player's file
    // that holds none keeps following the defaults. A file that didn't load
    // is left alone (false, logged), as is one already recording `version`.
    // Every Save() writes it too.
    bool RecordVersion(std::string_view version);

    // The display rates (whole Hz) the refresh-rate notice was closed for
    // (video/refresh_notice.h): [app] refresh_notices in settings.toml.
    // Record adds one, in memory and in the file, as RecordVersion does (only
    // the [app] table is rewritten); any thread.
    bool RefreshNoticeShown(int hz);
    bool RecordRefreshNotice(int hz);

    // The "no rumble over USB" note for an Xbox controller on a Mac
    // (hid/rumble_note.h) was closed: [app] xbox_usb_rumble_note in
    // settings.toml. Record sets it, in memory and in the file, as
    // RecordRefreshNotice does; any thread.
    bool RumbleNoteShown();
    bool RecordRumbleNote();

    // The hint for opening the settings (ui/menu_hint.h) was closed, or the
    // settings were opened: [app] menu_hint in settings.toml. Record sets
    // it, in memory and in the file, as RecordRefreshNotice does; any thread.
    bool MenuHintRecorded();
    bool RecordMenuHint();
}

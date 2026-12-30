// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Internal Resolution's Auto on iPhones and iPads: how many host pixels per
// guest pixel (sx x sy, video::AutoRenderScale's budget) the GPU gets, chip
// by chip. A pure function of the GPU's name, for tests/scale_budget_test.cpp.
// And on desktop Linux by the GPU's kind and maker (DeviceScaleBudget, below),
// with the rule for which GPUs take Windows' Intel integrated-GPU defaults
// (IntelIntegratedDefaults).
//
// Only chips measured to hold a race at 60 fps with headroom, and to stay out
// of serious thermal throttling over a long session, get more than 1x1. Any
// other chip, a newer one included, keeps 1x1 until it is measured: a phone
// that renders too much heats up and throttles to 30 fps mid-session, which
// is worse than a softer picture. None has qualified yet: the A20 Pro (iPhone
// 18 Pro Max) reaches the serious thermal state at 1x1 already (on a
// charger), so it keeps 1x1 too, and Settings > Graphics > Internal
// Resolution > 2x stays the player's choice.
#pragma once
#include <cstdint>
#include <string_view>

namespace video
{
    struct ScaleBudget
    {
        // At most this many host pixels per guest pixel (1: 1x1, 4: 2x2).
        uint32_t pixels = 1;
        // Why, for the log ("[renderer] Auto internal resolution: ...").
        const char* reason = "";
    };

    // The budget for the GPU that MoltenVK names `gpuName` (Metal's device
    // name, "Apple A20 Pro GPU", "Apple M2 GPU").
    ScaleBudget MobileScaleBudget(std::string_view gpuName);

    // Where the game runs, for DeviceScaleBudget. Linux is desktop Linux
    // (SteamOS and other distributions), not Android.
    enum class System
    {
        Windows,
        Linux,
        Android,
        MacOS,
        IOS,
    };

    inline constexpr uint32_t kIntelVendor = 0x8086;

    // Whether a GPU of Vulkan device type `type` (VkPhysicalDeviceType's
    // values: 1 integrated, 2 discrete, 3 virtual, 4 CPU) and PCI vendor
    // `vendor` on `system` takes Windows' defaults for an Intel integrated
    // GPU: an integrated GPU of vendor 0x8086 on Windows or desktop Linux.
    // On Windows, all of them (video/presenter.cpp IntegratedGpuDefaults,
    // which keeps its own check of the same GPUs): fewer and lighter render
    // passes, the shadow map's copy, Internal Resolution Auto at 1x,
    // Anti-Aliasing Off and Anisotropic Filtering 2x. On desktop Linux the
    // renderer's part only (the presenter's integratedGpuDefaults: the five
    // pass toggles and the shadow map's copy, renderer.cpp
    // PassDefaultsForDevice; deferred shadow resolves, gpu/
    // shadow_defer_default.h; Auto at 1x, DeviceScaleBudget below), measured
    // on an Arrow Lake laptop with Mesa's ANV (GitHub #121: GPU executing
    // -1.3 to -2.6 ms a race frame, 46.2 -> 50.7 fps); not Anti-Aliasing or
    // Anisotropic Filtering, which change the picture and weren't tried
    // there. Intel's discrete GPUs (Arc), AMD's and NVIDIA's (the Steam Deck,
    // the Steam Machine) and Qualcomm's (the Steam Frame) don't; nor does
    // anything on Android, macOS or iOS. Vulkan-free, for
    // tests/intel_defaults_test.cpp.
    constexpr bool IntelIntegratedDefaults(int type, uint32_t vendor, System system)
    {
        return type == 1 && vendor == kIntelVendor && (system == System::Windows || system == System::Linux);
    }

    // Internal Resolution Auto's budget for a GPU of Vulkan device type
    // `type` (VkPhysicalDeviceType's values: 1 integrated, 2 discrete, 3
    // virtual, 4 CPU) and PCI vendor `vendor` on `system`, before a chip's
    // own rule (renderer.cpp ReadRenderScale: MobileScaleBudget on iPhones
    // and iPads, 9 on a Mac's M3-or-later Max or Ultra): 6 on a discrete GPU,
    // 4 on any other, and 1 on an Intel integrated GPU on Windows and on
    // desktop Linux. Auto would take 2x2 there for a 1080p screen or larger,
    // four times 1x's pixels. On Windows a UHD 620 races at ~20 fps at 1x,
    // GPU-bound (video/presenter.cpp IntegratedGpuDefaults, which decides it
    // there, with the other defaults it sets). On Linux an Arrow Lake laptop
    // (Core Ultra 5 225U, Mesa 26.0.2's ANV) took 2x2 for its 1920x1200
    // screen and raced at 26-32 fps, the GPU busy 31-38 ms a frame (GitHub
    // #121). Those GPUs are IntelIntegratedDefaults' (above), which says
    // what else they take on Linux. Intel's discrete GPUs (Arc), AMD's and
    // NVIDIA's (the Steam Deck, the Steam Machine) and Qualcomm's (the Steam
    // Frame) keep 6 or 4. A value in settings.toml and NFSMW_RENDER_SCALE win
    // over Auto, as everywhere.
    // Only desktop Linux calls it (renderer.cpp ReadRenderScale; presenter.cpp
    // asks IntelIntegratedDefaults for its log line and the renderer's other
    // defaults); Windows keeps its own check of the same GPUs
    // (IntegratedGpuDefaults), and the other systems the plain 6 or 4.
    // Vulkan-free, for tests/scale_budget_test.cpp.
    constexpr uint32_t DeviceScaleBudget(int type, uint32_t vendor, System system)
    {
        if (IntelIntegratedDefaults(type, vendor, system))
            return 1;
        return type == 2 ? 6 : 4;
    }

    // Whether Internal Resolution's Auto, with `budget` on `system`, renders
    // the 1x entry's own rows (video::OneXRowsAuto; renderer.cpp
    // WantedRenderScale): at a budget of 1 on Windows and desktop Linux, an
    // Intel integrated GPU there (DeviceScaleBudget, IntegratedGpuDefaults).
    // A picture taller than 16:9 then renders as Settings > Video > Internal
    // Resolution > 1x renders it, 1280x800 for 16:10 (1920x1200, 2560x1600),
    // where the budget's whole 1x1 stretched 720 rows to it: 1x10/9 is 1.11
    // host pixels per guest pixel, over the budget video::NativeAuto holds
    // to (GitHub #121). 16:9 is 1x1 either way, and a wider picture stays at
    // 1x1 (the 1x entry's own columns there would be more pixels than Auto
    // has had on these GPUs, unmeasured). Split screen's cap, at most Auto's,
    // follows. iPhones and iPads (budget 1 on every chip), macOS and Android
    // keep budget 1's whole 1x1 (false), and Smooth Motion's Auto (half the
    // budget, one scale both ways) is unchanged everywhere.
    constexpr bool AutoIsOneXEntry(uint32_t budget, System system)
    {
        return budget == 1 && (system == System::Windows || system == System::Linux);
    }

    // Whether a step of Internal Resolution, num / den host pixels for each
    // guest one, is that scale both ways whatever the picture's shape
    // (renderer.cpp WantedRenderScale): 1x and 0.75x on Android. Everywhere
    // else, and above 1x there too, a step gives a picture wider or taller
    // than 16:9 its own columns or rows (video::NativeShape). On a wide phone
    // in Fill Screen that made 1x 1.219x1, a scaled picture with all that
    // belongs to one (its own resolves, memory and untiles): on a Pixel 7 Pro
    // 51 % more GPU time in the menu, 108 % in the title and 150 % in the
    // films than Auto, which is 1x1 there. Whoever picks 1x or 0.75x on a
    // phone wants less work than Auto, not more.
    constexpr bool StepIsSquare(uint32_t num, uint32_t den, System system)
    {
        return system == System::Android && num <= den;
    }
}

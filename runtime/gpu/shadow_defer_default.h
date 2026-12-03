// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// NFSMW_SHADOW_DEFER on desktop Linux: deferred shadow resolves
// (gpu/shadow_lend.h) on by default where they were measured, chosen in
// renderer.cpp Initialize from the Vulkan driver
// (VkPhysicalDeviceDriverProperties::driverID) and video/steam_device.h:
//   - Turnip, Mesa's Adreno driver: the Steam Frame's GPU (an Adreno 750) and
//     driver. Linux arm64 is how the code knows the Frame, but other arm64
//     Linux machines run other drivers, so it asks for Turnip;
//   - RADV on a Steam Deck (DMI "Valve" "Jupiter" or "Galileo"). The Steam
//     Machine ("Fremont", RADV too) is no Deck and stays off: there no frame
//     gain was measured (2026-11-28).
// Every other driver and machine keeps it off. Apple, Android and Windows
// have it on by default by renderer.cpp's constant and never use this file.
//
// Measured on the Steam Frame (Turnip under the launcher's TU_DEBUG=sysmem,
// 2026-11-28),
// 3 runs an arm, fresh HOMEs seeded with each arm's warm-up cache:
//   - 1x start line: GPU executing 8.80 against 9.39 ms (-0.58 ms, -6.2 %),
//     the run ranges apart, both at 903 MHz and 60.00 fps;
//   - 1x city drive: 59.01 against 58.79 fps (+0.22, apart), executing
//     -0.56 ms, 12 against 14 of 69 windows below 59.5, fewer [hitch] lines;
//   - 2x (GPU-bound) city drive: 35.59 against 34.72 fps (+0.88, apart),
//     executing -0.58 ms; but there +17 [hitch] lines in the city (6.0-6.6
//     against 5.4-5.9 a 120-frame window) at the same late-frame rate, and
//     14-15 heat-guard freezes a run against 9-13 (the same 21-24 s frozen);
//   - NFSMW_SHADOW_VERIFY: 11,432 deferred resolves compared, 0 texels differ;
//     "D32_SFLOAT_S8_UINT features 0x1ff81 (its depth sampled in place)".
// Turnip's tiled path (NFSMW_TURNIP_SYSMEM=0) was not measured.
//
// Measured on a Steam Deck OLED ("Valve Galileo", AMD Custom GPU 0932, RADV
// VANGOGH, Mesa 26.2.0-devel; 2026-11-28), D against A pooled over two rounds:
//   - handheld (1280x800): GPU executing -0.41 ms (-3.6 %), apart in 16 of 16
//     runs, no fps change, watts overlapping, hitches no worse pooled;
//   - 1080 (docked size, GPU-bound): +1.11 fps (+2.0 %), apart, at the same
//     clock and watts; one 1080 run of 5 had 9 [hitch] lines at the run's
//     heaviest scene moment;
//   - NFSMW_SHADOW_VERIFY: 16,940 deferred resolves, 0 texels differ;
//     "features 0x1d601 (its depth sampled in place)".
// The Steam Deck LCD ("Jupiter") was NOT measured; it takes the default too,
// [inferred] from the same VanGogh APU family and the same driver (RADV).
#pragma once
#include <cstdint>
#include <cstring>

namespace gpu
{
    constexpr uint32_t kDriverMesaRadv = 3;     // VkDriverId VK_DRIVER_ID_MESA_RADV
    constexpr uint32_t kDriverMesaTurnip = 18;  // VkDriverId VK_DRIVER_ID_MESA_TURNIP

    // The default before the variable: on (1) with Turnip, or with RADV on a Steam Deck
    // (steamDeck: video::ThisSteamDevice() == SteamDevice::Deck); off (0) everywhere else.
    constexpr int ShadowDeferDefault(uint32_t driverId, bool steamDeck)
    {
        return driverId == kDriverMesaTurnip || (driverId == kDriverMesaRadv && steamDeck) ? 1 : 0;
    }

    // Why, for the log line "[renderer] shadow defer on|off|alt (<why>; NFSMW_SHADOW_DEFER overrides)".
    constexpr const char* ShadowDeferWhy(uint32_t driverId, bool steamDeck)
    {
        return driverId == kDriverMesaTurnip ? "Turnip: on by default"
            : driverId == kDriverMesaRadv && steamDeck ? "a Steam Deck with RADV: on by default"
            : "not Turnip, not a Steam Deck with RADV: off by default";
    }

    // NFSMW_SHADOW_DEFER's value. env: the variable (null when it isn't set), which wins:
    // "alt" 2 (odd 120-frame windows only), '1' 1, anything else 0; unset: deviceDefault.
    inline int ShadowDeferValue(const char* env, int deviceDefault)
    {
        return !env ? deviceDefault : std::strcmp(env, "alt") == 0 ? 2 : env[0] == '1' ? 1 : 0;
    }
}

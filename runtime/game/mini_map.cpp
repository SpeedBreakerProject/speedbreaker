// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See mini_map.h.
//
// One function override (the generated functions are weak; no ppc/
// regeneration): sub_8229AD70, the mini-map's update (r3 = the mini-map). The
// game's own runs first; then the four tiles' texture corners it has just
// written are widened by the half texel the drawing takes off.
// NFSMW_MINI_MAP=0 leaves them as the game has them (an A/B switch).
// NFSMW_MINI_MAP_LOG=1: once a second (stderr), how many updates ran and how
// many tiles no longer had the corners of the update before, which would mean
// that something else writes them too.
#include <stdafx.h>
#include <region/region.h>
#include "mini_map.h"

#include <kernel/function.h>

#include <bit>
#include <chrono>
#include <cstdlib>
#include <mutex>

extern "C" PPC_FUNC(__imp__sub_8229AD70);

namespace
{
    using namespace game::mini_map;

    const bool s_enabled = [] {
        const char* v = std::getenv("NFSMW_MINI_MAP");
        const bool on = !(v && v[0] == '0');
        if (!on)
            fprintf(stderr, "[minimap] NFSMW_MINI_MAP=0: the mini-map's tiles as the game draws them (a texel missing at each join)\n");
        return on;
    }();
    const bool s_log = [] {
        const char* v = std::getenv("NFSMW_MINI_MAP_LOG");
        return v && v[0] && v[0] != '0';
    }();

    // The corners of the tile's texture, in the guest's memory; 0 without one.
    uint32_t CornersOf(uint8_t* base, uint32_t miniMap, uint32_t tile)
    {
        const uint32_t object = PPC_LOAD_U32(miniMap + kTiles + 4 * tile);
        const uint32_t data = object ? PPC_LOAD_U32(object + kObjectData) : 0;
        return data ? data + kCorners : 0;
    }

    Corners Load(uint8_t* base, uint32_t at)
    {
        auto f = [&](uint32_t offset) { return std::bit_cast<float>(uint32_t(PPC_LOAD_U32(at + offset))); };
        return { f(0), f(4), f(8), f(12) };
    }

    void Store(uint8_t* base, uint32_t at, const Corners& c)
    {
        PPC_STORE_U32(at + 0, std::bit_cast<uint32_t>(c.u0));
        PPC_STORE_U32(at + 4, std::bit_cast<uint32_t>(c.v0));
        PPC_STORE_U32(at + 8, std::bit_cast<uint32_t>(c.u1));
        PPC_STORE_U32(at + 12, std::bit_cast<uint32_t>(c.v1));
    }

    // NFSMW_MINI_MAP_LOG (the game's main thread alone runs the update).
    struct Watch
    {
        uint32_t at[kTileCount] = {};
        Corners wrote[kTileCount] = {};
        uint32_t updates = 0, changed = 0;
        std::chrono::steady_clock::time_point since = std::chrono::steady_clock::now();
    };
    Watch s_watch;
}

SB_HOOK(sub_8229AD70)
{
    const uint32_t miniMap = ctx.r3.u32;
    if (s_log)
    {
        for (uint32_t i = 0; i < kTileCount; i++)
            if (const uint32_t at = CornersOf(base, miniMap, i); at && at == s_watch.at[i] && !(Load(base, at) == s_watch.wrote[i]))
                s_watch.changed++;
        s_watch.updates++;
        if (const auto now = std::chrono::steady_clock::now(); now - s_watch.since >= std::chrono::seconds(1))
        {
            const Corners& c = s_watch.wrote[0];
            fprintf(stderr, "[minimap] %u updates, %u tiles changed since the update before; the upper left tile %.6f %.6f %.6f %.6f\n",
                s_watch.updates, s_watch.changed, c.u0, c.v0, c.u1, c.v1);
            s_watch.updates = s_watch.changed = 0;
            s_watch.since = now;
        }
    }
    SB_ORIGINAL(sub_8229AD70)(ctx, base);
    if (!s_enabled && !s_log)
        return;
    for (uint32_t i = 0; i < kTileCount; i++)
    {
        const uint32_t at = CornersOf(base, miniMap, i);
        if (!at)
            continue;
        const Corners c = Load(base, at);
        if (s_enabled && AsRead(c))
        {
            Store(base, at, Widened(c));
            static std::once_flag once;
            std::call_once(once, [] {
                fprintf(stderr, "[minimap] the mini-map's tiles meet: their texture widened by the half texel the game trims "
                                "(NFSMW_MINI_MAP=0: as the game draws them)\n");
            });
        }
        else if (s_enabled)
        {
            static std::once_flag once;
            std::call_once(once, [&] {
                fprintf(stderr, "[minimap] unexpected texture corners (tile %u: %g %g %g %g): left as the game has them\n", i, c.u0, c.v0, c.u1, c.v1);
            });
        }
        s_watch.at[i] = at;
        s_watch.wrote[i] = Load(base, at);
    }
}

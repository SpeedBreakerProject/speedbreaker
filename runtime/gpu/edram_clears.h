// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// What a depth target starts from (gpu/renderer.cpp; header only,
// tests/edram_clears_test.cpp).
//
// The 360's render targets share 10 MB of EDRAM, 2048 tiles of 80x16
// samples. The renderer gives each layout (base, format, pitch) an image of
// its own, made the first time the game draws with it; on the console that
// memory already holds what the layouts before it left there. The game counts
// on it: every resolve of the scene clears its depth, and when the game
// changes how a frame is tiled, the next frame draws with LEQUAL and no clear
// of its own, over what the old layout's last resolve cleared. From zero
// (the nearest depth) every draw failed, and that frame's world was black
// under the HUD.
//
// The bases need not be the same: the scene's depth is a 1280-wide tile at
// base 1328 (720 lines), one at 1312 (736 lines) or two 640-wide ones with 2x
// MSAA at 1312, all three up to the last tile. So the clears are kept by the
// tiles they cover, and a new depth target starts from the newest one that
// touches its own.
#pragma once
#include <algorithm>
#include <array>
#include <cstdint>

namespace gpu::edram
{
    inline constexpr uint32_t kTiles = 2048;
    inline constexpr uint32_t kTileWidth = 80, kTileLines = 16;  // samples of 32 bits

    struct Tiles
    {
        uint32_t first = 0, end = 0;  // [first, end)
        constexpr bool Touches(const Tiles& o) const { return first < o.end && o.first < end; }
        constexpr bool operator==(const Tiles&) const = default;
    };

    // The tiles under the pixel lines y0 to y1 of a depth surface `pitch`
    // pixels wide. msaaLog2: 0; 1: two samples a pixel, one above the other;
    // 2: four, 2x2. (Past the last tile the console starts again from the
    // first; the game never does: cut off.)
    constexpr Tiles DepthTiles(uint32_t base, uint32_t pitch, uint32_t msaaLog2, int32_t y0, int32_t y1)
    {
        const uint32_t perRow = std::max(1u, ((pitch << (msaaLog2 >= 2)) + kTileWidth - 1) / kTileWidth);
        const uint32_t from = uint32_t(std::max(y0, 0)) << (msaaLog2 >= 1);
        const uint32_t to = uint32_t(std::max(y1, 0)) << (msaaLog2 >= 1);
        return { std::min(kTiles, base + from / kTileLines * perRow), std::min(kTiles, base + (to + kTileLines - 1) / kTileLines * perRow) };
    }

    // The depth clears so far, the newest of each range of tiles.
    class DepthClears
    {
    public:
        struct Clear
        {
            Tiles tiles;
            float depth = 0.0f;
            uint32_t stencil = 0;
            uint64_t order = 0;  // 0: none
        };

        void Record(const Tiles& tiles, float depth, uint32_t stencil)
        {
            if (tiles.first >= tiles.end)
                return;
            // The same range's entry, or else the oldest.
            Clear* entry = &m_clears[0];
            for (Clear& c : m_clears)
            {
                if (c.order && c.tiles == tiles)
                {
                    entry = &c;
                    break;
                }
                if (c.order < entry->order)
                    entry = &c;
            }
            *entry = { tiles, depth, stencil, ++m_order };
        }

        // The newest that touches `tiles`; null: none has.
        const Clear* Newest(const Tiles& tiles) const
        {
            const Clear* newest = nullptr;
            for (const Clear& c : m_clears)
                if (c.order && c.tiles.Touches(tiles) && (!newest || c.order > newest->order))
                    newest = &c;
            return newest;
        }

    private:
        std::array<Clear, 32> m_clears{};  // (the game clears about ten ranges)
        uint64_t m_order = 0;
    };
}

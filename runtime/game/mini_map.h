// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The mini-map's road tiles meet at their joins (game/mini_map.cpp hooks the
// game; tests/mini_map_test.cpp checks this header and that file). GitHub
// issue #145: TheDomTron found that the tiles are drawn with their texture
// from 0.0039 to 0.9961 instead of 0 to 1.
//
// The HUD's mini-map is a grid of 8x8 tiles of 128x128 texels
// (<map>_CHOP0..63) cut edge to edge: no texel is in two tiles. Its update,
// sub_8229AD70 (r3 = the mini-map), picks the four tiles around the car for
// four front end objects (TRACK_MAP1..4: upper left, upper right, lower left,
// lower right), quads of 128x128 units that meet in the middle, and hands
// each its texture's corners on every call (sub_82301660, keys 5 and 6, which
// writes them to [object + 44] + 68..80 too): 0 and 1, as the map's zoom
// ([mini-map + 168]) is always 1.
//
// When a tile is drawn, sub_824457B0 moves its corners inward by half a texel
// (0.5 / width, 0.5 / height), as it does for every front end quad: a guard
// against the texels beside a picture in a shared texture. So a tile shows
// 127 of its 128 texels stretched over 128 units: right in its middle, half a
// texel off at each edge, and the other way in the tile beside it. At a join
// one texel of map is missing, and a road that crosses it jumps by up to one
// unit (1.5 pixels at 720p, 4.5 at 4K). The 360 shows the same.
//
// The fix widens the four tiles' corners by that half texel after the game's
// update, so the guard's move ends on the game's own corners. The game writes
// them again on every call: nothing adds up. A texture mod's tiles are larger,
// but the game still has them as 128 wide and its guard moves the corners by
// the same share. The tiles clamp at their edges (all of the game's 5,650
// have one mip and don't tile), so nothing comes in from the opposite side.
#pragma once
#include <cstdint>

namespace game::mini_map
{
    // The mini-map's four tiles (this = r3): pointers to their FEObjects.
    constexpr uint32_t kTiles = 60;
    constexpr uint32_t kTileCount = 4;
    // An FEObject's data, and in a picture's its texture's corners: the upper
    // left's u and v, then the lower right's.
    constexpr uint32_t kObjectData = 44;
    constexpr uint32_t kCorners = 68;

    // A tile's texels on a side, as the game has it.
    constexpr float kTileTexels = 128.0f;
    // sub_824457B0's move, a share of the texture.
    constexpr float kTrim = 0.5f / kTileTexels;

    struct Corners
    {
        float u0, v0, u1, v1;
        bool operator==(const Corners&) const = default;
    };

    // What the update hands a tile: within the texture, the upper left before
    // the lower right. Anything else is left as it is.
    constexpr bool AsRead(const Corners& c)
    {
        return c.u0 >= 0.0f && c.v0 >= 0.0f && c.u1 <= 1.0f && c.v1 <= 1.0f && c.u0 < c.u1 && c.v0 < c.v1;
    }

    // The corners that the game's trim turns into `c`.
    constexpr Corners Widened(const Corners& c)
    {
        return { c.u0 - kTrim, c.v0 - kTrim, c.u1 + kTrim, c.v1 + kTrim };
    }
}

// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// A render pass's area and the clears pending on its attachments
// (gpu/renderer.cpp BeginPass; header only, tests/pass_area_test.cpp).
//
// A pass's area (VkRenderingInfo::renderArea: what a tile GPU loads, clears
// and stores; MoltenVK's render target runs from (0,0) to the area's far
// corner) is the union of what the draw or clear beginning it touches, the
// open pass's area when that draw's targets are the open pass's (the pass
// restarts over both), and every clear pending on an attached target (a
// resolve's clear, deferred into the target's next pass: it must land
// there), clamped to the attachments' common size.
//
// A pending clear that covers the whole area becomes its attachment's load
// op (VK_ATTACHMENT_LOAD_OP_CLEAR: nothing loaded, no draw). Any other is
// drawn inside the pass (vkCmdClearAttachments): on Turnip that turns early
// depth rejection (LRZ) off for the whole pass ("Disabling LRZ because
// 'CmdClearAttachments'"), and on MoltenVK it is a draw of its own.
//
// The scene is drawn untiled (renderer.cpp TileShift): tile 0 draws the
// whole frame into one target sized as what fits in EDRAM from its base at
// one sample a pixel (the depth at base 1024, pitch 1280: 1280x1024). Its
// draws' scissor is that whole target, or with NFSMW_UNTILED_AREA (Apple's
// default) the pixels inside their viewport (gpu/split_views.h
// ViewportPixels: 1280x720). Its clears are the previous frame's three tile
// resolves' (rows 0-256, 256-512, 512-720), which NFSMW_CLEAR_FLUSH_RECT
// joins into one 1280x720 clear per target as they come (Adjoins, same
// value): a load op for the cut pass, an in-pass clear for the whole
// target's. Every rectangle here is in host pixels, each edge the guest
// edge's (gpu/render_scale.h EdgeAt), so bands that share a guest edge
// share the host one at every internal resolution.
#pragma once

#include <algorithm>
#include <cstdint>

namespace gpu::pass_area
{
    // Rectangles are VkRect2D-shaped: any type with offset.x, offset.y,
    // extent.width and extent.height (renderer.cpp passes VkRect2D).
    template <class R>
    constexpr int32_t X1(const R& r) { return r.offset.x + int32_t(r.extent.width); }
    template <class R>
    constexpr int32_t Y1(const R& r) { return r.offset.y + int32_t(r.extent.height); }

    template <class R>
    constexpr bool Contains(const R& outer, const R& inner)
    {
        return inner.offset.x >= outer.offset.x && inner.offset.y >= outer.offset.y && X1(inner) <= X1(outer) && Y1(inner) <= Y1(outer);
    }

    template <class R>
    constexpr R Union(const R& a, const R& b)
    {
        const int32_t x0 = std::min(a.offset.x, b.offset.x), y0 = std::min(a.offset.y, b.offset.y);
        const int32_t x1 = std::max(X1(a), X1(b)), y1 = std::max(Y1(a), Y1(b));
        R r{};
        r.offset.x = x0;
        r.offset.y = y0;
        r.extent.width = uint32_t(x1 - x0);
        r.extent.height = uint32_t(y1 - y0);
        return r;
    }

    template <class R>
    constexpr bool Overlaps(const R& a, const R& b)
    {
        return a.offset.x < X1(b) && b.offset.x < X1(a) && a.offset.y < Y1(b) && b.offset.y < Y1(a);
    }

    // Stacked or side by side with a whole edge in common: their union is
    // exactly the two.
    template <class R>
    constexpr bool Adjoins(const R& a, const R& b)
    {
        if (a.offset.x == b.offset.x && X1(a) == X1(b))
            return Y1(a) == b.offset.y || Y1(b) == a.offset.y;
        if (a.offset.y == b.offset.y && Y1(a) == Y1(b))
            return X1(a) == b.offset.x || X1(b) == a.offset.x;
        return false;
    }

    // `area` clamped to the attachments' common size w x h (empty, at the
    // nearest edge, where it lies outside).
    template <class R>
    constexpr R Clamp(const R& area, uint32_t w, uint32_t h)
    {
        const int32_t x0 = std::clamp(area.offset.x, 0, int32_t(w)), y0 = std::clamp(area.offset.y, 0, int32_t(h));
        const int32_t x1 = std::clamp(X1(area), x0, int32_t(w)), y1 = std::clamp(Y1(area), y0, int32_t(h));
        R r{};
        r.offset.x = x0;
        r.offset.y = y0;
        r.extent.width = uint32_t(x1 - x0);
        r.extent.height = uint32_t(y1 - y0);
        return r;
    }

    // What a clear pending on an attachment becomes in a pass over `area`:
    // its load op when it covers the area, else a clear inside the pass.
    enum class ClearOp { Load, InPass };
    template <class R>
    constexpr ClearOp ClearAs(const R& clear, const R& area)
    {
        return Contains(clear, area) ? ClearOp::Load : ClearOp::InPass;
    }

    // A pending clear reaching past the pass is consumed there all the same:
    // the part outside the area is not cleared (BeginPass logs it once per
    // target). The area holds every pending clear of its attachments, so
    // only one past the attachments' common size (a larger target attached
    // with a smaller one) does.
    template <class R>
    constexpr bool ReachesPast(const R& clear, const R& area)
    {
        return !Contains(area, clear);
    }
}

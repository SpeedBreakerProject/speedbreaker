// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Where the game's picture goes on a screen of any shape, and the view
// scales it is rendered with (game/ultrawide). Pure functions, for
// tests/picture_fit_test.cpp.
//
// The game renders a 16:9 frame (1280x720). With Aspect Ratio on Auto ("Fill
// Screen") a screen of another shape is filled: the frame is stretched to it
// and the game's view is changed so the stretch doesn't distort it.
//   - Wider than 16:9 by more than 1% (an ultrawide, a 19.5:9 iPhone): Hor+,
//     scaleX = 16:9 / screen aspect.
//   - Narrower than 16:9 by more than kTallMinStretch, 1% (16:10: the Steam
//     Deck, 16:10 Macs; a 3:2 screen, a 4:3 iPad): Vert+, scaleY = screen
//     aspect / 16:9, the same horizontal view with more above and below it.
//     Down to 4:3: a screen narrower still (5:4, portrait) shows a 4:3
//     picture, letterboxed.
// Otherwise (16:9 within those margins, the 16:9 setting, or a ppc/ without
// the hooks) the 16:9 frame is letterboxed as it always was.
#pragma once
#include <gpu/render_scale.h>

#include <cstdint>
#include <string>
#include <string_view>

namespace video
{
    // The narrowest picture Vert+ makes: 4:3, at most 4/3 the vertical
    // view's tan of the half-angle.
    constexpr float kTallMinAspect = 4.0f / 3.0f;
    // Vert+ when 16:9 is wider than the screen by more than this factor,
    // the same 1% margin as Hor+: 16:10 (1.11: the Steam Deck's 1280x800,
    // 16:10 Macs), 3:2 (1.19) and a 4:3 iPad (1.33) fill. 16:9 itself, and
    // a screen within 1% of it (1360x768), keeps the letterboxed 16:9 frame.
    // The frame's 720 rows used to be stretched to the Deck's 800 (1.11) at
    // 1x; now they are rendered as 800 host rows (NativeShape, GitHub #34).
    constexpr float kTallMinStretch = 1.01f;

    struct PictureFit
    {
        // The view scales the frame is rendered with (game::SetAspectScale):
        // at most one is below 1.
        float scaleX = 1.0f, scaleY = 1.0f;
        // The picture on the screen, centred.
        int32_t width = 0, height = 0;
    };

    // The fit for a new frame of frameW x frameH (its shape: 1280x720 at any
    // internal resolution) on a screenW x screenH swapchain. fillWide and
    // fillTall: the setting is Auto and the game has the hooks for Hor+ and
    // Vert+ (game::HooksActive, game::TallHooksActive).
    PictureFit FitPicture(uint32_t screenW, uint32_t screenH, float frameW, float frameH, bool fillWide, bool fillTall);

    // Where a frame rendered with the view scales (scaleX, scaleY) goes: the
    // frame letterboxed for 1, 1; else stretched to the shape of the view it
    // shows, which fills the screen (within a pixel) unless it was rendered
    // for another one (a redraw after a resize) or clamped to 4:3.
    PictureFit PlacePicture(uint32_t screenW, uint32_t screenH, float frameW, float frameH, float scaleX, float scaleY);

    // The 16:9 band of a frame image of width x height texels (any internal
    // resolution) rendered with the view scales (scaleX, scaleY): what a
    // 16:9 screen shows, the columns [x0, x1) and rows [y0, y1) whose
    // centres lie inside clip +-scaleX and +-scaleY, by gpu::bars::Edge's
    // rule, so the presenter splits a frame where the renderer's band clip
    // and edge-bar fills do. The whole image at 1, 1.
    struct FrameBand
    {
        int32_t x0 = 0, x1 = 0, y0 = 0, y1 = 0;
    };
    FrameBand BandOf(uint32_t width, uint32_t height, float scaleX, float scaleY);

    // Auto internal resolution: the render scale (sx x sy host pixels per
    // guest pixel, 1-3 each) for a picture covering regionW x regionH of the
    // screen (video::FrameRegion), within `budget` host pixels per guest
    // pixel.
    void AutoRenderScale(uint32_t regionW, uint32_t regionH, uint32_t budget, uint32_t& sx, uint32_t& sy);

    // Native rows and columns (GitHub #34): a picture covering regionW x
    // regionH narrower than 16:9 (Vert+) keeps `base` across and gets the
    // rows its shape asks at that many columns; a wider one (Hor+) keeps
    // `base` down and gets the columns. So 1x on a Steam Deck's 1280x800
    // renders 1280x800 (1x10/9), the presenter showing it 1:1, not the 720
    // rows of a 16:9 frame stretched to 800; 1.5x on 1920x1200 renders
    // 1920x1200 and 2x on a 3440x1440 ultrawide 3440x1440. A picture within
    // 0.5% of 16:9 (a letterboxed 16:9 box, as AutoRenderScale tells it)
    // keeps `base` both ways, exactly as before. No region: `base` too.
    gpu::RenderScale NativeShape(gpu::AxisScale base, uint32_t regionW, uint32_t regionH);

    // Auto with native rows and columns: Auto's whole scale sx x sy
    // (AutoRenderScale's), unless the picture is Vert+ or Hor+ and NativeShape
    // at its scale across (Vert+) or down (Hor+) fits the budget too (the
    // Deck's 1x10/9 within 4; 3440x1440's 2.6875x2 within 6, in place of
    // 3x2): then that.
    gpu::RenderScale NativeAuto(uint32_t sx, uint32_t sy, uint32_t regionW, uint32_t regionH, uint32_t budget);
    // AutoRenderScale's scale through NativeAuto.
    gpu::RenderScale AutoNativeScale(uint32_t regionW, uint32_t regionH, uint32_t budget);

    // Split screen: the world is drawn twice a frame (two views, each with
    // its own shadow and environment maps), into the same pixels a single
    // view fills. A scale (Internal Resolution's, Auto's) with more host
    // pixels than Auto's for the picture (AutoNativeScale: at most what
    // covers the screen, within `budget`) gets Auto's while split screen
    // lasts; one at or under it is kept. 3440x1440 at 3x: 4.031x3 (5160x2160)
    // -> 2.6875x2 (3440x1440). tests/picture_fit_test.cpp.
    gpu::RenderScale SplitScreenScale(gpu::RenderScale want, uint32_t regionW, uint32_t regionH, uint32_t budget);

    // `want`, or `cap` where `want` has more host pixels per guest pixel:
    // SplitScreenScale's rule with its cap given (renderer.cpp, split screen
    // where Auto is OneXRowsAuto).
    inline gpu::RenderScale AtMostScale(gpu::RenderScale want, gpu::RenderScale cap)
    {
        const uint64_t w = uint64_t(want.x.num) * want.y.num * cap.x.den * cap.y.den;
        const uint64_t c = uint64_t(cap.x.num) * cap.y.num * want.x.den * want.y.den;
        return w > c ? cap : want;
    }

    // Auto at 1x with the picture's own rows (video::AutoIsOneXEntry: an
    // Intel integrated GPU on Windows or desktop Linux): a picture taller
    // than 16:9 (Vert+) gets the 1x entry's scale, NativeShape at 1x
    // (1920x1200 and 1280x800: 1x10/9, 1280x800); a 16:9 picture 1x1 (the
    // same either way), and a wider one (Hor+) 1x1 too, not the 1x entry's
    // own columns. tests/scale_budget_test.cpp.
    inline gpu::RenderScale OneXRowsAuto(uint32_t regionW, uint32_t regionH)
    {
        const gpu::RenderScale entry = NativeShape({ 1, 1 }, regionW, regionH);
        return entry.x.IsOne() ? entry : gpu::RenderScale::Whole(1, 1);
    }

    // Settings > Video > Internal Resolution's menu text for an entry: its
    // name ("1x", the table's label up to " (", so "1x (720p)" gives "1x")
    // and the size it renders for the picture now, `scale` being that
    // entry's scale for it (gpu::renderer::InternalResolutionScale): "1x
    // (1280x800)" on a Steam Deck filled, "1.5x (1920x1200)", "1x (1280x720)"
    // at 16:9 or with Aspect Ratio 16:9, "1x (1720x720)" on a 3440x1440
    // ultrawide; Auto's says what Auto picked: "Auto (1280x800)".
    // tests/resolution_label_test.cpp.
    std::string ResolutionLabel(std::string_view label, gpu::RenderScale scale);
}

// Tests for gpu/pass_area.h: a render pass's area and the clears pending on its attachments (renderer.cpp BeginPass).
// The rectangle rules; the clear-to-load-op rule; the scene's three tile clears joined into one (NFSMW_CLEAR_FLUSH_RECT) at
// every internal resolution, a load op of the pass cut to the viewport (NFSMW_UNTILED_AREA) and a clear inside the whole
// target's (1280x1024 at 1x); a cube face's and the shadow map's; renderer.cpp is read (argv[1]) to check BeginPass and
// ClearRect apply them. Header only; from the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/pass_area_test.cpp -o build/pass_area_test &&
//   build/pass_area_test runtime/gpu/renderer.cpp
#include <gpu/pass_area.h>
#include <gpu/render_scale.h>
#include <gpu/split_views.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using namespace gpu::pass_area;

// VkRect2D's shape.
struct Rect
{
    struct { int32_t x, y; } offset;
    struct { uint32_t width, height; } extent;
};
static Rect R(int32_t x, int32_t y, uint32_t w, uint32_t h)
{
    Rect r{};
    r.offset.x = x;
    r.offset.y = y;
    r.extent.width = w;
    r.extent.height = h;
    return r;
}
static bool Same(const Rect& a, const Rect& b)
{
    return a.offset.x == b.offset.x && a.offset.y == b.offset.y && a.extent.width == b.extent.width && a.extent.height == b.extent.height;
}
#define RECT(r) (r).extent.width, (r).extent.height, (r).offset.x, (r).offset.y

// renderer.cpp's HostRect: a guest rectangle's host pixels at `s` (each edge the guest edge's; a negative edge is 0).
static Rect HostRect(const gpu::RenderScale& s, int32_t x0, int32_t y0, int32_t x1, int32_t y1)
{
    const int32_t hx0 = s.x.EdgeAt(x0), hy0 = s.y.EdgeAt(y0), hx1 = s.x.EdgeAt(x1), hy1 = s.y.EdgeAt(y1);
    return R(hx0, hy0, uint32_t(std::max(hx1 - hx0, 0)), uint32_t(std::max(hy1 - hy0, 0)));
}

// ClearRect's pending list for one target and one clear value (NFSMW_CLEAR_FLUSH_RECT): a clear adjoining the newest
// pending one joins it; a newer clear covering an older one replaces it.
static void Pend(std::vector<Rect>& pending, Rect rect)
{
    if (!pending.empty() && Adjoins(pending.back(), rect))
    {
        rect = Union(pending.back(), rect);
        pending.pop_back();
    }
    std::erase_if(pending, [&](const Rect& pc) { return Contains(rect, pc); });
    pending.push_back(rect);
}

// BeginPass's area for a pass begun by a draw with scissor `scissor` on targets w x h with these pending clears.
static Rect PassArea(Rect scissor, const std::vector<Rect>& pending, uint32_t w, uint32_t h)
{
    for (const Rect& pc : pending)
        scissor = Union(scissor, pc);
    return Clamp(scissor, w, h);
}

int main(int argc, char** argv)
{
    // The rectangle rules.
    CHECK(Contains(R(0, 0, 1280, 720), R(0, 0, 1280, 720)), "a rectangle holds itself");
    CHECK(Contains(R(0, 0, 1280, 1024), R(0, 0, 1280, 720)) && !Contains(R(0, 0, 1280, 720), R(0, 0, 1280, 1024)), "rows past 720");
    CHECK(!Contains(R(1, 0, 10, 10), R(0, 0, 5, 5)) && !Contains(R(0, 0, 10, 10), R(5, 5, 10, 1)), "edges");
    CHECK(Same(Union(R(0, 0, 1280, 256), R(0, 256, 1280, 256)), R(0, 0, 1280, 512)), "stacked bands");
    CHECK(Same(Union(R(10, 10, 5, 5), R(0, 0, 1, 1)), R(0, 0, 15, 15)), "the bounding box");
    CHECK(Adjoins(R(0, 0, 1280, 256), R(0, 256, 1280, 256)) && Adjoins(R(0, 256, 1280, 256), R(0, 0, 1280, 256)), "stacked, either order");
    CHECK(Adjoins(R(0, 0, 640, 720), R(640, 0, 640, 720)), "side by side");
    CHECK(!Adjoins(R(0, 0, 1280, 256), R(0, 264, 1280, 256)), "a gap between");
    CHECK(!Adjoins(R(0, 0, 1280, 256), R(0, 256, 1272, 256)), "not a whole edge in common");
    CHECK(!Adjoins(R(0, 0, 1280, 256), R(0, 0, 1280, 256)), "the same band is not beside itself");
    CHECK(Overlaps(R(0, 0, 10, 10), R(9, 9, 2, 2)) && !Overlaps(R(0, 0, 10, 10), R(10, 0, 2, 2)), "overlap is strict");
    CHECK(Same(Clamp(R(0, 0, 1280, 1024), 1280, 1024), R(0, 0, 1280, 1024)), "inside");
    CHECK(Same(Clamp(R(-8, -8, 2000, 2000), 1280, 1024), R(0, 0, 1280, 1024)), "past every edge");
    CHECK(Clamp(R(1400, 0, 100, 100), 1280, 1024).extent.width == 0, "outside: empty");

    // The clear-to-load-op rule: a pending clear covering the pass's area is its load op, any other is drawn inside it.
    CHECK(ClearAs(R(0, 0, 1280, 720), R(0, 0, 1280, 720)) == ClearOp::Load, "the area exactly");
    CHECK(ClearAs(R(0, 0, 1280, 768), R(0, 0, 1280, 720)) == ClearOp::Load, "more than the area");
    CHECK(ClearAs(R(0, 0, 1280, 720), R(0, 0, 1280, 1024)) == ClearOp::InPass, "less than the area");
    CHECK(ClearAs(R(0, 256, 1280, 256), R(0, 0, 1280, 720)) == ClearOp::InPass, "a band");
    CHECK(ReachesPast(R(0, 0, 1280, 768), R(0, 0, 1280, 720)) && !ReachesPast(R(0, 0, 1280, 720), R(0, 0, 1280, 1024)), "past");

    // The scene at every internal resolution (render_scale.h; Vert+ scales y more on screens narrower than 16:9). The
    // console renders the 4x MSAA 1280x720 frame in three EDRAM tiles of 256 rows; untiled, each tile's resolve reads and
    // clears its band at screen rows 0-256, 256-512, 512-720 (the last one 208 rows: NFSMW_LOG_RESOLVES), colour and depth
    // alike. The target: what fits in EDRAM from the depth's base 1024 at pitch 1280, one sample a pixel: 1280x1024.
    const gpu::AxisScale scales[][2] = {
        { { 1, 1 }, { 1, 1 } }, { { 3, 2 }, { 3, 2 } }, { { 2, 1 }, { 2, 1 } }, { { 3, 1 }, { 3, 1 } },
        { { 3, 2 }, { 2, 1 } }, { { 2, 1 }, { 3, 1 } }, { { 1, 1 }, { 3, 2 } }, { { 2, 1 }, { 5, 2 } },
    };
    int cases = 0;
    for (auto& s : scales)
    {
        const gpu::RenderScale scale{ s[0], s[1] };
        const uint32_t w = scale.x.Size(1280), h = scale.y.Size(1024);
        std::vector<Rect> pending;
        for (const int32_t y : { 0, 256, 512 })
            Pend(pending, HostRect(scale, 0, y, 1280, std::min(y + 256, 720)));
        const Rect frame = HostRect(scale, 0, 0, 1280, 720);
        CHECK(pending.size() == 1 && Same(pending[0], frame), "%u/%u x %u/%u: the bands join into the frame (%zu: %ux%u@%d,%d)",
            s[0].num, s[0].den, s[1].num, s[1].den, pending.size(), RECT(pending[0]));
        // NFSMW_UNTILED_AREA: the draws are cut to the pixels inside their 1280x720 viewport (x 640 +- 640, y 360 +- 360,
        // D3D centres), so the pass is the frame and its clears are load ops.
        const gpu::split_views::GuestRect v = gpu::split_views::ViewportPixels(640.0f, 640.0f, 360.0f, 360.0f, 0.0f, 0.0f, true, 1280, 1024);
        const Rect cut = PassArea(HostRect(scale, v.x0, v.y0, v.x1, v.y1), pending, w, h);
        CHECK(Same(cut, frame), "%u/%u x %u/%u: the cut pass is the frame (%ux%u@%d,%d)", s[0].num, s[0].den, s[1].num, s[1].den, RECT(cut));
        CHECK(ClearAs(pending[0], cut) == ClearOp::Load && !ReachesPast(pending[0], cut), "%u/%u x %u/%u: a load op", s[0].num, s[0].den,
            s[1].num, s[1].den);
        // Off: the draws' scissor is the whole target, and the frame's clear is drawn inside the pass.
        const Rect whole = PassArea(HostRect(scale, 0, 0, 1280, 1024), pending, w, h);
        CHECK(Same(whole, R(0, 0, w, h)), "%u/%u x %u/%u: the whole target (%ux%u@%d,%d)", s[0].num, s[0].den, s[1].num, s[1].den, RECT(whole));
        CHECK(ClearAs(pending[0], whole) == ClearOp::InPass, "%u/%u x %u/%u: in the pass", s[0].num, s[0].den, s[1].num, s[1].den);
        cases++;
    }
    CHECK(cases == 8, "%d scale cases", cases);
    // At 1x and 2x the passes are the ones the Steam Frame's trace and the pass profile name.
    {
        const gpu::RenderScale x1{ { 1, 1 }, { 1, 1 } }, x2{ { 2, 1 }, { 2, 1 } };
        CHECK(Same(PassArea(HostRect(x1, 0, 0, 1280, 1024), {}, 1280, 1024), R(0, 0, 1280, 1024)), "1x off: 1280x1024");
        CHECK(Same(PassArea(HostRect(x2, 0, 0, 1280, 1024), {}, 2560, 2048), R(0, 0, 2560, 2048)), "2x off: 2560x2048");
        CHECK(Same(HostRect(x2, 0, 0, 1280, 720), R(0, 0, 2560, 1440)), "2x on: 2560x1440");
    }

    // A clear the draws don't reach still widens the pass: it must land there (a band only a clear covers).
    {
        std::vector<Rect> pending{ R(0, 0, 1280, 720) };
        const Rect area = PassArea(R(0, 0, 640, 360), pending, 1280, 1024);
        CHECK(Same(area, R(0, 0, 1280, 720)) && ClearAs(pending[0], area) == ClearOp::Load, "a quarter-frame draw: %ux%u@%d,%d", RECT(area));
    }
    // A newer clear that covers an older one replaces it; one that doesn't adjoin the newest stays apart.
    {
        std::vector<Rect> pending;
        Pend(pending, R(0, 0, 256, 256));
        Pend(pending, R(0, 0, 1280, 720));
        CHECK(pending.size() == 1 && Same(pending[0], R(0, 0, 1280, 720)), "covered: %zu", pending.size());
        Pend(pending, R(0, 800, 1280, 8));
        CHECK(pending.size() == 2, "apart: %zu", pending.size());
        const Rect area = PassArea(R(0, 0, 1280, 720), pending, 1280, 1024);
        CHECK(Same(area, R(0, 0, 1280, 808)) && ClearAs(pending[0], area) == ClearOp::InPass && ClearAs(pending[1], area) == ClearOp::InPass,
            "two apart: both inside the pass %ux%u@%d,%d", RECT(area));
    }
    // A cube face: a 256x256 viewport at 0,0 in the 280-pitch surface (NFSMW_CUBE_AA's size), each face resolved and cleared
    // there; the sun's 1600x1600 shadow map (at Shadow Resolution's 2.25x1: 3600x1600), cleared whole by its resolve.
    {
        std::vector<Rect> pending;
        Pend(pending, R(0, 0, 256, 256));
        const gpu::split_views::GuestRect v = gpu::split_views::ViewportPixels(128.0f, 128.0f, 128.0f, 128.0f, 0.0f, 0.0f, true, 1280, 896);
        const Rect cut = PassArea(R(v.x0, v.y0, uint32_t(v.x1 - v.x0), uint32_t(v.y1 - v.y0)), pending, 1280, 896);
        CHECK(Same(cut, R(0, 0, 256, 256)) && ClearAs(pending[0], cut) == ClearOp::Load, "a face cut: %ux%u@%d,%d", RECT(cut));
        const Rect whole = PassArea(R(0, 0, 1280, 896), pending, 1280, 896);
        CHECK(ClearAs(pending[0], whole) == ClearOp::InPass, "a face, the whole wide target: in the pass");
        const gpu::RenderScale shadow{ { 9, 4 }, { 1, 1 } };
        std::vector<Rect> map{ HostRect(shadow, 0, 0, 1600, 1600) };
        const Rect pass = PassArea(HostRect(shadow, 0, 0, 1600, 1600), map, shadow.x.Size(1600), shadow.y.Size(1600));
        CHECK(Same(pass, R(0, 0, 3600, 1600)) && ClearAs(map[0], pass) == ClearOp::Load, "the shadow map: %ux%u@%d,%d", RECT(pass));
    }

    // renderer.cpp applies them.
    if (argc > 1)
    {
        std::ifstream f(argv[1]);
        std::stringstream ss;
        ss << f.rdbuf();
        const std::string src = ss.str();
        CHECK(!src.empty(), "read %s", argv[1]);
        auto has = [&](const char* text) { return src.find(text) != std::string::npos; };
        CHECK(has("#include \"pass_area.h\""), "the header");
        CHECK(has("bool Contains(const VkRect2D& outer, const VkRect2D& inner) { return gpu::pass_area::Contains(outer, inner); }") &&
                has("VkRect2D Union(const VkRect2D& a, const VkRect2D& b) { return gpu::pass_area::Union(a, b); }") &&
                has("bool Adjoins(const VkRect2D& a, const VkRect2D& b) { return gpu::pass_area::Adjoins(a, b); }") &&
                has("bool Overlaps(const VkRect2D& a, const VkRect2D& b) { return gpu::pass_area::Overlaps(a, b); }"),
            "the renderer's rectangle rules are this header's");
        CHECK(has("s_passArea = gpu::pass_area::Clamp(area, w, h);"), "BeginPass clamps the area to the attachments");
        CHECK(has("bool whole = gpu::pass_area::ClearAs(it->rect, s_passArea) == gpu::pass_area::ClearOp::Load;"),
            "BeginPass's load op rule");
        CHECK(has("area = Union(area, pc.rect);"), "BeginPass widens the area to every pending clear of its attachments");
        CHECK(has("Adjoins(s_pendingClears[i].rect, rect))"), "ClearRect joins a band to the newest pending clear");
        CHECK(has("vkCmdClearAttachments(s_cmd, 1, &ca, 1, &cr);"), "the rest are cleared inside the pass");
    }
    else
    {
        printf("  (no renderer.cpp given: its use not checked)\n");
    }

    if (g_failures)
    {
        printf("pass_area_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("pass_area_test: all passed\n");
    return 0;
}

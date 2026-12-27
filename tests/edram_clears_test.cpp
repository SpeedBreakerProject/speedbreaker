// Tests for gpu::edram (runtime/gpu/edram_clears.h): the EDRAM tiles a depth
// clear covers, for the game's own layouts, and what a new depth target
// starts from: the newest clear of any of its tiles, whichever base it was
// made at (from zero, a race's first frame on a new layout was black under
// the HUD). renderer.cpp is read to check it records and uses them.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/edram_clears_test.cpp -o build/edram_clears_test
//   build/edram_clears_test runtime/gpu/renderer.cpp
#include <gpu/edram_clears.h>

#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <utility>

using namespace gpu::edram;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

// NFSMW's depth surfaces, as its bug reports and logs name them: all of them
// end at EDRAM's last tile, so the base says how many tiles each has.
struct Layout { const char* name; uint32_t base, pitch, msaaLog2; int32_t lines; };
static const Layout kScene{ "the scene, one tile", 1328, 1280, 0, 720 };
static const Layout kSceneTall{ "the scene, one tile of 736 lines", 1312, 1280, 0, 736 };
static const Layout kSceneHalves{ "the scene, two 640-wide tiles, 2x MSAA", 1312, 640, 1, 736 };
static const Layout kShadowMap{ "the sun's shadow map", 48, 1600, 0, 1600 };
static const Layout kCubeFace{ "a face of the car's cube, 4x MSAA", 1824, 280, 2, 256 };
static const Layout kHalf{ "a half-size pass", 1864, 640, 0, 368 };

static Tiles TilesOf(const Layout& l) { return DepthTiles(l.base, l.pitch, l.msaaLog2, 0, l.lines); }

static void TestTiles()
{
    for (const Layout& l : { kScene, kSceneTall, kSceneHalves, kShadowMap, kCubeFace, kHalf })
    {
        const Tiles t = TilesOf(l);
        CHECK(t.first == l.base && t.end == kTiles, "%s: tiles %u-%u", l.name, t.first, t.end);
    }
    // Part of a surface: whole rows of tiles, from the one the first line is in.
    CHECK((DepthTiles(1328, 1280, 0, 256, 512) == Tiles{ 1328 + 16 * 16, 1328 + 32 * 16 }), "a band");
    CHECK((DepthTiles(1328, 1280, 0, 8, 24) == Tiles{ 1328, 1328 + 2 * 16 }), "a band off the tiles' lines");
    CHECK((DepthTiles(0, 640, 1, 8, 16) == Tiles{ 8, 16 }), "2x MSAA: 8 lines of pixels fill a tile");
    CHECK((DepthTiles(0, 81, 0, 0, 1) == Tiles{ 0, 2 }), "a pitch that isn't whole tiles");
    // Nothing: no tiles. Past the end: cut off.
    CHECK(DepthTiles(1328, 1280, 0, 5, 5).first <= DepthTiles(1328, 1280, 0, 5, 5).end, "an empty rectangle");
    CHECK((DepthTiles(1328, 1280, 0, 0, 4000) == Tiles{ 1328, kTiles }), "past the last tile");
    CHECK((DepthTiles(1328, 1280, 0, -16, 16) == Tiles{ 1328, 1344 }), "a negative line");
}

static void TestNewLayouts()
{
    // Before any clear: none (the renderer's zero).
    DepthClears none;
    CHECK(!none.Newest(TilesOf(kScene)), "no clear yet");

    // The players' order: races on the scene's one tile (base 1328), then
    // the 736-line one or the two halves (both base 1312, where nothing was
    // ever cleared), then the other of the two.
    for (const auto& [first, second] : { std::pair(kSceneTall, kSceneHalves), std::pair(kSceneHalves, kSceneTall) })
    {
        DepthClears clears;
        for (int frame = 0; frame < 100; frame++)
            clears.Record(TilesOf(kScene), 1.0f, 0);
        const DepthClears::Clear* c = clears.Newest(TilesOf(first));
        CHECK(c && c->depth == 1.0f && c->stencil == 0 && c->tiles == TilesOf(kScene), "%s: starts at %g", first.name, c ? c->depth : 0.0f);
        clears.Record(TilesOf(first), 1.0f, 0);
        c = clears.Newest(TilesOf(second));
        CHECK(c && c->depth == 1.0f && c->stencil == 0 && c->tiles == TilesOf(first), "%s: starts at %g", second.name, c ? c->depth : 0.0f);
    }

    // The newest one wins, whatever its base; a clear of other tiles doesn't count.
    DepthClears order;
    order.Record(TilesOf(kSceneTall), 0.25f, 1);
    order.Record(TilesOf(kScene), 0.5f, 2);
    order.Record({ 0, 48 }, 0.75f, 3);
    const DepthClears::Clear* c = order.Newest(TilesOf(kSceneHalves));
    CHECK(c && c->depth == 0.5f && c->stencil == 2, "the newest clear of its tiles: %g", c ? c->depth : 0.0f);
    order.Record(TilesOf(kSceneTall), 0.125f, 4);
    c = order.Newest(TilesOf(kSceneHalves));
    CHECK(c && c->depth == 0.125f && c->stencil == 4, "the same range again: %g", c ? c->depth : 0.0f);
    CHECK(!order.Newest({ 48, 1312 }), "tiles no clear has touched");
    CHECK(!order.Newest({ 100, 100 }), "no tiles");
    c = order.Newest({ 47, 49 });
    CHECK(c && c->depth == 0.75f, "one tile in common");
}

static void TestMany()
{
    // One range cleared again and again pushes no other out.
    DepthClears clears;
    clears.Record({ 0, 10 }, 0.5f, 0);
    for (int i = 0; i < 10000; i++)
        clears.Record({ 100, 200 }, 1.0f, 0);
    const DepthClears::Clear* c = clears.Newest({ 0, 10 });
    CHECK(c && c->depth == 0.5f, "a range cleared once is kept");

    // More ranges than it keeps: the oldest go.
    DepthClears many;
    for (uint32_t i = 0; i < 40; i++)
        many.Record({ i, i + 1 }, 1.0f, i);
    CHECK(!many.Newest({ 7, 8 }) && many.Newest({ 8, 9 }) && many.Newest({ 39, 40 }), "the newest 32");
    // A clear of nothing is none.
    DepthClears empty;
    empty.Record({ 5, 5 }, 1.0f, 0);
    CHECK(!empty.Newest({ 0, kTiles }), "an empty clear");
}

// renderer.cpp: a resolve's depth clear is recorded with the tiles it has in
// EDRAM (before a frame's second tile is moved to its place on the wide host
// target), and a new depth target asks for the newest one.
static void TestRenderer(const char* path)
{
    std::ifstream f(path);
    std::stringstream s;
    s << f.rdbuf();
    const std::string text = s.str();
    CHECK(!text.empty(), "%s can't be read", path);
    const size_t resolve = text.find("void Resolve()"), record = text.find("s_depthClears.Record(gpu::edram::DepthTiles("),
        shift = text.find("// Clears (in host target coordinates, see TileShift).");
    CHECK(resolve != text.npos && record != text.npos && shift != text.npos && resolve < record && record < shift,
        "a resolve's depth clear is recorded before the tile shift");
    const size_t create = text.find("std::unique_ptr<RenderTarget> CreateTarget("), newest = text.find("s_depthClears.Newest(tiles)"),
        clear = text.find("vkCmdClearDepthStencilImage(s_cmd, rt->image.image", create);
    CHECK(create != text.npos && newest != text.npos && clear != text.npos && create < newest && newest < clear,
        "a new depth target starts from the newest clear");
}

int main(int argc, char** argv)
{
    TestTiles();
    TestNewLayouts();
    TestMany();
    if (argc > 1)
        TestRenderer(argv[1]);
    printf("edram_clears_test: %s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}

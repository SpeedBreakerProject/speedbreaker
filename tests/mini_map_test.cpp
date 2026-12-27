// Tests for game::mini_map (runtime/game/mini_map.h): where a road ends up on
// the HUD's mini-map, whose four tiles the game draws a texel short, with the
// fix and without (GitHub issue #145), and the hook in game/mini_map.cpp.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/mini_map_test.cpp -o build/mini_map_test
//   build/mini_map_test runtime/game/mini_map.cpp
// The game's side is simulated as the guest does it: the update hands a tile's
// corners over (sub_8229AD70), the drawing moves them inward by half a texel
// of the size the game has for the texture (sub_824457B0), and the texture is
// sampled bilinearly, clamped at its edges.
#include <game/mini_map.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace
{
    using namespace game::mini_map;

    constexpr Corners kWhole{ 0.0f, 0.0f, 1.0f, 1.0f };

    // sub_824457B0 on the first texture: 0.5 / width and / height, with the
    // size the game has (a texture mod's tile is still 128 to it).
    Corners Trimmed(const Corners& c)
    {
        const float t = 0.5f / 128.0f;
        return { c.u0 + t, c.v0 + t, c.u1 - t, c.v1 - t };
    }

    // The map's column under a point of a row of tiles: each texel holds its
    // own column's middle, so a sample is the place on the map it shows.
    // `at`: units from the left tile's left edge (128 a tile); `texels`: a
    // tile's real width.
    double Shown(double at, const Corners& handed, int texels)
    {
        const int tile = std::min(int(at / 128.0), 1);
        const Corners c = Trimmed(handed);
        const double u = c.u0 + (c.u1 - c.u0) * (at - tile * 128.0) / 128.0;
        const double x = u * texels - 0.5;
        const double x0 = std::floor(x), f = x - x0;
        auto texel = [&](double i) { return (std::clamp(i, 0.0, texels - 1.0) + 0.5) * 128.0 / texels + tile * 128.0; };
        return texel(x0) * (1.0 - f) + texel(x0 + 1.0) * f;
    }

    struct Row
    {
        double mean = 0;       // how far off the map is shown, units
        double worst = 0;      // the worst of it
        double beside = 0;     // half a texel or more from the join and the ends: the worst there
        double jump = 0;       // what a road moves by across the join, seen a unit to each side
    };

    // Two tiles side by side, as the update hands them over and `hook` leaves them.
    template <class Hook>
    Row Measure(Hook hook, int texels)
    {
        Row r;
        const Corners c = hook(kWhole);
        const int steps = 2 * 128 * 16;
        const double half = 0.5 * 128.0 / texels;
        for (int i = 0; i < steps; i++)
        {
            const double at = (i + 0.5) / 16.0, off = std::abs(Shown(at, c, texels) - at);
            r.mean += off / steps;
            r.worst = std::max(r.worst, off);
            const double inTile = std::fmod(at, 128.0);
            if (inTile > half && inTile < 128.0 - half)
                r.beside = std::max(r.beside, off);
        }
        r.jump = std::abs((Shown(129.0, c, texels) - 129.0) - (Shown(127.0, c, texels) - 127.0));
        return r;
    }

    // What the fix is for: roads where the map has them, on both sides of a join.
    template <class Hook>
    bool Meets(Hook hook, int texels)
    {
        const Row r = Measure(hook, texels);
        return r.beside < 0.001 && r.jump < 0.001 && r.mean < 0.01;
    }

    Corners Fixed(const Corners& c)
    {
        return AsRead(c) ? Widened(c) : c;
    }

    void TestTheGames()
    {
        // As TheDomTron measured them (0.00390625 to 0.99609375).
        CHECK(Trimmed(kWhole) == (Corners{ 0.00390625f, 0.00390625f, 0.99609375f, 0.99609375f }), "the game's trim");
        const auto own = [](const Corners& c) { return c; };
        const Row r = Measure(own, 128);
        CHECK(r.worst > 0.49 && r.worst < 0.51, "half a texel off at a tile's edge: %f", r.worst);
        CHECK(r.mean > 0.24 && r.mean < 0.26, "a quarter of a texel on average: %f", r.mean);
        CHECK(r.jump > 0.97 && r.jump < 1.0, "a road jumps by about a unit at the join: %f", r.jump);
        CHECK(!Meets(own, 128), "the game's own tiles don't meet");
        // A mod's sharper tiles: the same share is trimmed, the same jump.
        const Row mod = Measure(own, 512);
        CHECK(mod.jump > 0.97 && mod.jump < 1.0, "with 512 texels a tile: %f", mod.jump);
    }

    void TestFixed()
    {
        for (int texels : { 128, 256, 512, 1024 })
        {
            const Row r = Measure(Fixed, texels);
            CHECK(Meets(Fixed, texels), "%d texels a tile: beside %f, jump %f, mean %f", texels, r.beside, r.jump, r.mean);
            // What is left: each side holds its last half texel.
            CHECK(r.worst <= 0.5 * 128.0 / texels + 1e-6, "%d texels a tile: %f", texels, r.worst);
        }
        // To the bit: the trim ends on the game's own corners.
        CHECK(Trimmed(Fixed(kWhole)) == kWhole, "the whole tile");
        for (const Corners& c : { Corners{ 0.25f, 0.25f, 1.0f, 1.0f }, Corners{ 0.0f, 0.5f, 0.75f, 1.0f }, Corners{ 0.0f, 0.0f, 0.5f, 0.5f } })
            CHECK(Trimmed(Fixed(c)) == c, "part of a tile: %g %g %g %g", c.u0, c.v0, c.u1, c.v1);
    }

    void TestLeftAlone()
    {
        // Widened already (an update that didn't write them): not again.
        CHECK(Fixed(Fixed(kWhole)) == Fixed(kWhole), "widened once");
        for (const Corners& c : { Corners{ 0, 0, 0, 0 }, Corners{ 1, 1, 0, 0 }, Corners{ 0, 0, 2, 2 }, Corners{ -0.5f, 0, 1, 1 }, Corners{ 0, 0, 1, 0 },
                 Corners{ NAN, 0, 1, 1 }, Corners{ 0, 0, 1, NAN } })
            CHECK(!AsRead(c), "%g %g %g %g is not a tile's", c.u0, c.v0, c.u1, c.v1);
        CHECK(AsRead(kWhole), "the whole tile is");
    }

    // Each of these must be told from the fix.
    void TestFaults()
    {
        const float t = kTrim;
        CHECK(!Meets([=](const Corners& c) { return Corners{ c.u0 + t, c.v0 + t, c.u1 - t, c.v1 - t }; }, 128), "trimmed again");
        CHECK(!Meets([=](const Corners& c) { return Corners{ c.u0 - t, c.v0 - t, c.u1, c.v1 }; }, 128), "the upper left alone");
        CHECK(!Meets([=](const Corners& c) { return Corners{ c.u0, c.v0, c.u1 + t, c.v1 + t }; }, 128), "the lower right alone");
        CHECK(!Meets([=](const Corners& c) { return Corners{ c.u0 - 2 * t, c.v0 - 2 * t, c.u1 + 2 * t, c.v1 + 2 * t }; }, 128), "a whole texel");
        CHECK(!Meets([=](const Corners& c) { return Corners{ c.u0 - t / 4, c.v0 - t / 4, c.u1 + t / 4, c.v1 + t / 4 }; }, 512), "half a texel of the mod's tile");
        CHECK(!Meets([=](const Corners& c) { return Widened(Widened(c)); }, 128), "widened twice");
    }

    // game/mini_map.cpp: the game's update first (it writes the corners), then
    // all four tiles, only corners as read, and the switch.
    bool HookReads(const std::string& s)
    {
        const size_t hook = s.find("SB_HOOK(sub_8229AD70)");
        if (hook == std::string::npos)
            return false;
        const size_t own = s.find("SB_ORIGINAL(sub_8229AD70)(ctx, base);", hook);
        const size_t loop = s.find("for (uint32_t i = 0; i < kTileCount; i++)", own == std::string::npos ? hook : own);
        const size_t test = s.find("if (s_enabled && AsRead(c))", loop == std::string::npos ? hook : loop);
        const size_t store = s.find("Store(base, at, Widened(c));", test == std::string::npos ? hook : test);
        return own != std::string::npos && loop != std::string::npos && test != std::string::npos && store != std::string::npos &&
            s.find("Store(base, at,", store + 1) == std::string::npos && s.find("Store(base, at,", hook) == store;
    }

    void TestHook(const char* path)
    {
        std::ifstream f(path, std::ios::binary);
        std::stringstream all;
        all << f.rdbuf();
        const std::string s = all.str();
        CHECK(HookReads(s), "%s: the update, then the tiles", path);
        auto without = [&](const std::string& a, const std::string& b) {
            std::string t = s;
            const size_t i = t.rfind(a);
            CHECK(i != std::string::npos, "%s has \"%s\"", path, a.c_str());
            if (i != std::string::npos)
                t.replace(i, a.size(), b);
            return t;
        };
        CHECK(!HookReads(without("    SB_ORIGINAL(sub_8229AD70)(ctx, base);\n", "")), "without the game's update");
        CHECK(!HookReads(without("s_enabled && AsRead(c)", "AsRead(c)")), "without the switch");
        CHECK(!HookReads(without("s_enabled && AsRead(c)", "s_enabled")), "any corners at all");
        CHECK(!HookReads(without("Store(base, at, Widened(c));", "Store(base, at, c);")), "the corners as they are");
        CHECK(!HookReads(without("i < kTileCount", "i < 1")), "one tile");
        // The stores before the game's update would be written over.
        std::string t = without("Store(base, at, Widened(c));", "");
        if (const size_t i = t.find("    SB_ORIGINAL(sub_8229AD70)(ctx, base);"); i != std::string::npos)
            t.insert(i, "    Store(base, at, Widened(c));\n");
        CHECK(!HookReads(t), "before the game's update");
    }
}

int main(int argc, char** argv)
{
    TestTheGames();
    TestFixed();
    TestLeftAlone();
    TestFaults();
    if (argc > 1)
        TestHook(argv[1]);
    if (g_failures)
    {
        printf("mini_map_test: %d checks FAILED\n", g_failures);
        return 1;
    }
    printf("mini_map_test: all checks passed\n");
    return 0;
}

// Tests for gpu::tiler (runtime/gpu/tiler_passes.h, Android's cheaper passes
// for tile GPUs): the switches' values and alt windows; which submits
// NFSMW_PASS_SUBMIT holds; NFSMW_SHADOW_CARRY's shaders (texts only: the depth
// read and written); NFSMW_BLOOM_HALF's reads against NFSMW_BLOOM=fill's
// (a model of the GPU's bilinear filter, 8 sub-texel bits as the Mali-G710
// reports, over the first pass's own taps on a 1280x720 scene, the edges
// included; and that odd corners would NOT match, the rule's reason); the
// presenter's anti-aliasing shader made a fragment shader. renderer.cpp and
// presenter.cpp are read to check that the header and every use of it are
// on Android only.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/tiler_passes_test.cpp -o build/tiler_passes_test
//   build/tiler_passes_test runtime/gpu/renderer.cpp runtime/video/presenter.cpp
#include <gpu/tiler_passes.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace gpu::tiler;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void TestSwitch()
{
    struct Case { const char* text; bool ok; uint32_t level; bool alt; };
    for (const Case& c : { Case{ nullptr, true, 0, false }, Case{ "0", true, 0, false }, Case{ "off", true, 0, false }, Case{ "1", true, 1, false },
             Case{ "on", true, 1, false }, Case{ "2", true, 2, false }, Case{ "alt", true, 1, true }, Case{ "alt2", true, 2, true },
             Case{ "", false, 0, false }, Case{ "yes", false, 0, false }, Case{ "12", false, 0, false }, Case{ "alt0", false, 0, false },
             Case{ "alt22", false, 0, false } })
    {
        Switch s{ 7, true };
        const bool ok = ParseSwitch(c.text, s);
        CHECK(ok == c.ok, "%s", c.text ? c.text : "(unset)");
        if (c.ok)
            CHECK(s.level == c.level && s.alt == c.alt, "%s: level %u alt %d", c.text ? c.text : "(unset)", s.level, int(s.alt));
        else
            CHECK(s.level == 7 && s.alt, "%s: left as it was", c.text);
    }
    Switch fallback{ 1, false }, s{};
    CHECK(ParseSwitch(nullptr, s, fallback) && s.level == 1, "unset takes the fallback");
    // alt: off in even windows, the level in odd ones (NFSMW_SHADOW_DEFER=alt's).
    const Switch alt{ 2, true }, on{ 1, false }, off{};
    for (uint64_t f : { 0ull, 1ull, 119ull })
        CHECK(LevelAt(alt, f) == 0 && LevelAt(on, f) == 1 && LevelAt(off, f) == 0, "frame %llu", (unsigned long long)f);
    for (uint64_t f : { 120ull, 200ull, 239ull })
        CHECK(LevelAt(alt, f) == 2 && LevelAt(on, f) == 1 && LevelAt(off, f) == 0, "frame %llu", (unsigned long long)f);
    CHECK(LevelAt(alt, 240) == 0, "frame 240");
    // The two measured keepers on by default, at level 1 (32-bit H), not in turn.
    CHECK(kBloomHalfDefault.level == 1 && !kBloomHalfDefault.alt && kPostAaFragDefault.level == 1 && !kPostAaFragDefault.alt, "defaults");
    Switch d{};
    CHECK(ParseSwitch(nullptr, d, kBloomHalfDefault) && d.level == 1 && ParseSwitch("0", d, kBloomHalfDefault) && d.level == 0,
        "unset: the default; =0: off");
}

static void TestCarry()
{
    // The depth written is the lent texel itself, at the pixel the pass
    // writes, through a full-screen triangle.
    const std::string vs = CarryVertexGlsl(), fs = CarryFragmentGlsl();
    CHECK(fs.find("gl_FragDepth = texelFetch(carried, ivec2(gl_FragCoord.xy), 0).r;") != std::string::npos, "the fragment shader");
    CHECK(fs.find("out ") == std::string::npos, "no colour output");
    CHECK(vs.find("gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);") != std::string::npos, "the full-screen triangle");
}

static void TestHoldsSubmit()
{
    // Held: 3 (after a ring batch) and 8 (after a draw), to a starving GPU,
    // only while a pass is open and the switch is on. Never: 1 ring full,
    // 2 a waiting guest, 4 the idle loop, 5 flush, 6 a write, 7 present,
    // 9 between passes.
    for (int why = 0; why <= 9; why++)
        for (uint32_t level : { 0u, 1u, 2u })
            for (bool open : { false, true })
            {
                const bool want = level && open && (why == 3 || why == 8);
                CHECK(HoldsSubmit(level, why, open) == want, "why %d level %u open %d", why, level, int(open));
            }
}

// ---- NFSMW_BLOOM_HALF: a model of the GPU's reads --------------------------
struct Image
{
    int w, h;
    std::vector<double> t;  // one channel
    double At(int x, int y) const
    {
        x = std::clamp(x, 0, w - 1);  // clamp to edge
        y = std::clamp(y, 0, h - 1);
        return t[size_t(y) * size_t(w) + size_t(x)];
    }
};

// Bilinear at normalized (u, v), clamp to edge; `bits` sub-texel bits of the
// weights (0: exact).
static double Bilinear(const Image& im, double u, double v, int bits)
{
    double x = u * im.w - 0.5, y = v * im.h - 0.5;
    double x0 = std::floor(x), y0 = std::floor(y);
    double fx = x - x0, fy = y - y0;
    if (bits)
    {
        const double q = double(1 << bits);
        fx = std::round(fx * q) / q;
        fy = std::round(fy * q) / q;
        if (fx >= 1.0) { fx = 0.0; x0 += 1.0; }
        if (fy >= 1.0) { fy = 0.0; y0 += 1.0; }
    }
    const int ix = int(x0), iy = int(y0);
    return (1 - fy) * ((1 - fx) * im.At(ix, iy) + fx * im.At(ix + 1, iy)) + fy * ((1 - fx) * im.At(ix, iy + 1) + fx * im.At(ix + 1, iy + 1));
}

// gpu/bloom.h's sbBloomBox: four reads one texel out on each diagonal.
static double Box(const Image& im, double u, double v, int bits)
{
    const double dx = 1.0 / im.w, dy = 1.0 / im.h;
    return 0.25 * (Bilinear(im, u - dx, v - dy, bits) + Bilinear(im, u + dx, v - dy, bits) + Bilinear(im, u - dx, v + dy, bits) +
                   Bilinear(im, u + dx, v + dy, bits));
}

// HalfBuildGlsl's H, then HalfReadGlsl's read.
static Image BuildHalf(const Image& im, int bits)
{
    Image h{ int(HalfSize(uint32_t(im.w))), int(HalfSize(uint32_t(im.h))), {} };
    h.t.resize(size_t(h.w) * size_t(h.h));
    for (int y = 0; y < h.h; y++)
        for (int x = 0; x < h.w; x++)
            h.t[size_t(y) * size_t(h.w) + size_t(x)] = Bilinear(im, double(2 * (x - 1) + 1) / im.w, double(2 * (y - 1) + 1) / im.h, bits);
    return h;
}
static double HalfRead(const Image& h, double u, double v, int bits)
{
    return Bilinear(h, (u * (h.w - 2) + 1.0) / h.w, (v * (h.h - 2) + 1.0) / h.h, bits);
}

static void TestBloomHalf()
{
    CHECK(HalfSize(1280) == 642 && HalfSize(720) == 362, "H's size");
    CHECK(HalfBuildGlsl(false).find("rgba32f) uniform writeonly image2D halfMeans;") != std::string::npos &&
        HalfBuildGlsl(true).find("rgba16f) uniform writeonly image2D halfMeans;") != std::string::npos, "H's formats");
    CHECK(!HalfFloat16(1) && HalfFloat16(2), "level 2: 16-bit floats");
    CHECK(std::string(HalfReadGlsl()).find("texture(s, (uv * (size - 2.0) + 1.0) / size, bias)") != std::string::npos, "H's read");
    CHECK(std::string(HalfVerifyGlsl()).find("kOx[4] = float[](-0.0046875, -0.0015625, 0.0015625, 0.0046875)") != std::string::npos,
        "the verify's taps");
    CHECK(HalfApplies(true, true, true, true, true, 1280, 720), "the scene");
    CHECK(!HalfApplies(false, true, true, true, true, 1280, 720) && !HalfApplies(true, false, true, true, true, 1280, 720), "wrap or border");
    CHECK(!HalfApplies(true, true, false, true, true, 1280, 720) && !HalfApplies(true, true, true, false, true, 1280, 720), "point filter");
    CHECK(!HalfApplies(true, true, true, true, false, 1280, 720), "mips");
    CHECK(!HalfApplies(true, true, true, true, true, 1281, 720) && !HalfApplies(true, true, true, true, true, 1280, 719), "odd size");

    // A 1280x720 scene of 8-bit values (k / 255), random with flat runs and edges.
    std::mt19937 rng(12345);
    Image scene{ 1280, 720, {} };
    scene.t.resize(1280 * 720);
    for (int y = 0; y < 720; y++)
        for (int x = 0; x < 1280; x++)
            scene.t[size_t(y) * 1280 + size_t(x)] = ((x / 7 + y / 5) % 3 == 0 ? double(rng() % 256) : double((x * 13 + y * 7) % 256)) / 255.0;
    // The first pass's taps (the game's constants c1-c16, in UV, as floats):
    // +-6 and +-2 scene texels from each 320x180 pixel's centre.
    const float ox[4] = { -0.0046875f, -0.0015625f, 0.0015625f, 0.0046875f }, oy[4] = { -0.00833333f, -0.00277778f, 0.00277778f, 0.00833333f };
    for (int bits : { 8, 0 })
    {
        const Image half = BuildHalf(scene, bits);
        double worst = 0, worstOdd = 0;
        for (int j = 0; j < 180; j++)
            for (int i = 0; i < 320; i++)
                for (int a = 0; a < 4; a++)
                    for (int b = 0; b < 4; b++)
                    {
                        // The interpolated coordinate plus the constant, in floats as the shader adds them.
                        const float u = (float(i) + 0.5f) / 320.0f + ox[a], v = (float(j) + 0.5f) / 180.0f + oy[b];
                        worst = std::max(worst, std::fabs(Box(scene, u, v, bits) - HalfRead(half, u, v, bits)));
                        // The same one texel over: an odd corner.
                        const double uo = double(u) + 1.0 / 1280, vo = double(v) + 1.0 / 720;
                        worstOdd = std::max(worstOdd, std::fabs(Box(scene, uo, vo, bits) - HalfRead(half, uo, vo, bits)));
                    }
        // 8 sub-texel bits: the taps (a few millionths of a texel off their
        // corners in floats) land exactly on them, and the two agree to the
        // sums' rounding. Exact weights: within those millionths.
        CHECK(worst < (bits ? 1e-12 : 2e-4), "%d sub-texel bits: max |fill - half| %.3g", bits, worst);
        CHECK(worstOdd > 1e-3, "%d bits: odd corners differ (max %.3g): the rule's reason", bits, worstOdd);
        if (bits)
        {
            // Level 2: H rounded to 16-bit floats (11 significant bits).
            Image h16 = half;
            for (double& t : h16.t)
            {
                int e;
                const double m = std::frexp(t, &e);
                t = t == 0 ? 0 : std::ldexp(std::round(m * 2048.0) / 2048.0, e);
            }
            double worst16 = 0;
            for (int j = 0; j < 180; j++)
                for (int i = 0; i < 320; i++)
                    for (int a = 0; a < 4; a++)
                        for (int b = 0; b < 4; b++)
                        {
                            const float u = (float(i) + 0.5f) / 320.0f + ox[a], v = (float(j) + 0.5f) / 180.0f + oy[b];
                            worst16 = std::max(worst16, std::fabs(Box(scene, u, v, bits) - HalfRead(h16, u, v, bits)));
                        }
            CHECK(worst16 < 1.0 / 2048, "16-bit H: max |fill - half| %.3g", worst16);
            printf("  NFSMW_BLOOM_HALF=2 model (16-bit H): max |fill - half| %.3g (an 8-bit step is %.3g)\n", worst16, 1.0 / 255);
        }
        printf("  NFSMW_BLOOM_HALF model, %d sub-texel bits: 921600 taps (320x180 x 16), max |fill - half| %.3g (odd corners: %.3g)\n", bits, worst, worstOdd);
    }
}

// ---- NFSMW_POST_AA_FRAG ----------------------------------------------------
static std::string ReadFile(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

static void TestAaFragment(const std::string& presenter)
{
    const size_t at = presenter.find("const char* kAaCs = R\"(");
    CHECK(at != std::string::npos, "presenter.cpp's kAaCs");
    if (at == std::string::npos)
        return;
    const size_t begin = at + strlen("const char* kAaCs = R\"(");
    const size_t end = presenter.find(")\";", begin);
    const std::string cs = presenter.substr(begin, end - begin);
    const std::string fs = AaFragmentGlsl(cs.c_str());
    CHECK(!fs.empty(), "kAaCs made a fragment shader");
    CHECK(fs.find("layout(location = 0) out vec4 sbAaColor;") != std::string::npos, "its output");
    CHECK(fs.find("ivec2 pix = ivec2(gl_FragCoord.xy);") != std::string::npos, "its pixel");
    CHECK(fs.find("imageStore") == std::string::npos && fs.find("dst") == std::string::npos && fs.find("local_size") == std::string::npos,
        "no storage image left");
    // Every other line as it was: the compute text with the four edits undone.
    std::string back = fs;
    auto undo = [&](const std::string& from, const std::string& to) {
        for (size_t p = back.find(from); p != std::string::npos; p = back.find(from, p + to.size()))
            back.replace(p, from.size(), to);
    };
    undo("#define sbAaStore(v) (sbAaColor = (v))\n", "");
    undo("sbAaStore(", "imageStore(dst, pix, ");
    undo("ivec2 pix = ivec2(gl_FragCoord.xy);", "ivec2 pix = ivec2(gl_GlobalInvocationID.xy);");
    undo("layout(location = 0) out vec4 sbAaColor;\n", "layout(local_size_x = 8, local_size_y = 8) in;\n");
    // (kAaCs declares its storage image right after its sampler.)
    undo("layout(set = 0, binding = 0) uniform sampler2D src;\n",
        "layout(set = 0, binding = 0) uniform sampler2D src;\nlayout(set = 0, binding = 1, rgba8) uniform writeonly image2D dst;\n");
    CHECK(back == cs, "only the four edits");
    CHECK(AaFragmentGlsl("void main() {}").empty() && AaFragmentGlsl(nullptr).empty(), "no markers: empty");
    CHECK(std::string(AaVerifyGlsl()).find("uniform texture2D computed;") != std::string::npos, "the verify's compare");
}

// ---- Android only ----------------------------------------------------------
// Lines of `text` (not comments) holding any of `names` outside a region of
// `#ifdef __ANDROID__` / `#if defined(__ANDROID__)` (its #else branch isn't).
static int OffAndroidUses(const std::string& text, std::initializer_list<const char*> names, const char* file)
{
    std::istringstream in(text);
    std::string line;
    std::vector<int> stack;  // 1: an Android-only region
    int bad = 0, n = 0;
    auto androidNow = [&] { for (int s : stack) if (s == 1) return true; return false; };
    while (std::getline(in, line))
    {
        n++;
        std::string t = line.substr(line.find_first_not_of(" \t") == std::string::npos ? line.size() : line.find_first_not_of(" \t"));
        if (t.rfind("#if", 0) == 0)
        {
            const bool android = t == "#ifdef __ANDROID__" || t == "#if defined(__ANDROID__)";
            stack.push_back(android ? 1 : 0);
            continue;
        }
        if (t.rfind("#else", 0) == 0 || t.rfind("#elif", 0) == 0)
        {
            if (!stack.empty() && stack.back() == 1)
                stack.back() = 2;  // the other branch
            continue;
        }
        if (t.rfind("#endif", 0) == 0)
        {
            if (!stack.empty())
                stack.pop_back();
            continue;
        }
        const std::string code = t.rfind("//", 0) == 0 ? std::string() : t.substr(0, t.find("//"));
        for (const char* name : names)
            if (code.find(name) != std::string::npos && !androidNow())
            {
                bad++;
                printf("  %s:%d off Android: %s\n", file, n, t.c_str());
            }
    }
    return bad;
}

int main(int argc, char** argv)
{
    TestSwitch();
    TestHoldsSubmit();
    TestCarry();
    TestBloomHalf();
    if (argc >= 3)
    {
        const std::string renderer = ReadFile(argv[1]), presenter = ReadFile(argv[2]);
        CHECK(!renderer.empty() && !presenter.empty(), "the sources");
        TestAaFragment(presenter);
        const auto names = { "tiler_passes.h", "gpu::tiler::", "NFSMW_PASS_SUBMIT", "NFSMW_BLOOM_HALF", "NFSMW_POST_AA_FRAG", "PassSubmitHold",
            "PassSubmitRelease", "BloomHalf", "TilerOnSwap", "AaFrag", "s_aaFrag", "bloomHalfSlots", "NFSMW_SHADOW_CARRY", "ShadowCarry",
            "s_carry", "s_half", "s_tilerFrame", "NFSMW_AFBC_PROBE", "AfbcProbe", "probeCompression", "compressionControl" };
        CHECK(OffAndroidUses(renderer, names, "renderer.cpp") == 0, "renderer.cpp: every use on Android only");
        CHECK(OffAndroidUses(presenter, names, "presenter.cpp") == 0, "presenter.cpp: every use on Android only");
        CHECK(renderer.find("#include \"tiler_passes.h\"") != std::string::npos && presenter.find("#include <gpu/tiler_passes.h>") != std::string::npos,
            "both include it");
    }
    else
        printf("  (no sources given: the source checks skipped)\n");
    if (g_failures)
    {
        printf("tiler_passes_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("tiler_passes_test: all passed\n");
    return 0;
}

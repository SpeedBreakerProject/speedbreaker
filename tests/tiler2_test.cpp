// Tests for gpu::tiler2 (runtime/gpu/tiler2.h, the further
// savings for tile GPUs, Android only): which idle-loop submits
// NFSMW_SUBMIT_HOLD holds; NFSMW_RING_SLOT's slot sizes; the submit reasons'
// names; NFSMW_PRE_ROTATE's turns (rectangles, pixels, points, the vertex
// shader's corners and the fragment shader's coordinates: each turned and
// turned back is where it was); NFSMW_FP16_PROBE's text; NFSMW_CUBE_PAIRS's
// frames. renderer.cpp, presenter.cpp and ui.cpp are read to check that the
// header and every use of it are on Android only.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/tiler2_test.cpp -o build/tiler2_test
//   build/tiler2_test runtime/gpu/renderer.cpp runtime/video/presenter.cpp runtime/ui/ui.cpp
#include <gpu/tiler2.h>

#include <cstdio>
#include <cstring>
#include <fstream>
#include <initializer_list>
#include <sstream>
#include <string>
#include <vector>

using namespace gpu::tiler2;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void TestHoldsDue()
{
    // Held only with the switch on, a pass open and the GPU at the depth (2
    // with eager writes) or deeper; never with fewer in flight (the GPU would
    // starve: the submit goes, as before).
    for (uint32_t level : { 0u, 1u, 2u })
        for (bool open : { false, true })
            for (size_t inFlight : { size_t(0), size_t(1), size_t(2), size_t(3), size_t(12) })
                for (uint32_t depth : { 1u, 2u })
                {
                    const bool want = level && open && inFlight >= depth;
                    CHECK(HoldsDue(level, open, inFlight, depth) == want, "level %u open %d in flight %zu depth %u", level, int(open), inFlight, depth);
                }
}

static void TestRingSlot()
{
    CHECK(kRingSlotBase == 16ull << 20, "the base slot: 16 MB as before");
    CHECK(RingSlotBytes(0) == 16ull << 20 && RingSlotBytes(1) == 24ull << 20 && RingSlotBytes(2) == 32ull << 20 &&
        RingSlotBytes(3) == 48ull << 20 && RingSlotBytes(4) == 64ull << 20 && RingSlotBytes(9) == 64ull << 20,
        "0: 16 MB, 1: 24, 2: 32, 3: 48, 4 and up: 64 MB");
    // Every size keeps the ring's 256-byte allocations aligned and a slot's
    // start a multiple of 64 KB (the constants' dynamic offsets, the index
    // buffer's base).
    for (uint32_t level = 0; level < 4; level++)
        CHECK(RingSlotBytes(level) % (64 << 10) == 0, "level %u", level);
    // On by default at level 2 (32 MB), not in turn; the variable wins.
    CHECK(kRingSlotDefault.level == 2 && !kRingSlotDefault.alt, "the default");
    gpu::tiler::Switch s{};
    CHECK(gpu::tiler::ParseSwitch(nullptr, s, kRingSlotDefault) && s.level == 2 && gpu::tiler::ParseSwitch("0", s, kRingSlotDefault) && s.level == 0,
        "unset: the default; =0: 16 MB");
    // The ring at 12 slots stays below the Mali-G710's 2 GB buffer ranges.
    CHECK(12 * RingSlotBytes(9) == 768ull << 20, "768 MB at most");
}

static void TestWhyNames()
{
    CHECK(sizeof(kSubmitWhyNames) / sizeof(kSubmitWhyNames[0]) == 10, "s_submitWhy's ten reasons");
    CHECK(!strcmp(kSubmitWhyNames[1], "ring") && !strcmp(kSubmitWhyNames[4], "due") && !strcmp(kSubmitWhyNames[7], "present"),
        "1 the ring, 4 the idle loop, 7 present");
}

static void TestPreRotate()
{
    using gpu::tiler2::Rect;
    CHECK(PreRotation(true, 2) == 1 && PreRotation(true, 8) == 3 && PreRotation(true, 1) == 0 && PreRotation(true, 4) == 0 &&
        PreRotation(false, 2) == 0, "ROTATE_90 -> 1, ROTATE_270 -> 3, else and off 0");
    // Every pixel of a small picture turned lands inside the turned image,
    // each on its own (a permutation), and RotateRect agrees with the pixels.
    for (uint32_t rot : { 1u, 3u })
    {
        const uint32_t W = 7, H = 4;
        std::vector<int> hit(W * H, 0);
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++)
            {
                uint32_t ox, oy;
                RotatePixel(rot, W, H, x, y, ox, oy);
                CHECK(ox < H && oy < W, "rot %u pixel %u,%u -> %u,%u inside", rot, x, y, ox, oy);
                if (ox < H && oy < W)
                    hit[oy * H + ox]++;
                const Rect r = RotateRect(rot, W, H, { int32_t(x), int32_t(y), 1, 1 });
                CHECK(r == (Rect{ int32_t(ox), int32_t(oy), 1, 1 }), "rot %u rect of pixel %u,%u", rot, x, y);
                // The pixel's centre goes to the turned pixel's centre.
                float px, py;
                RotatePoint(rot, float(W), float(H), x + 0.5f, y + 0.5f, px, py);
                CHECK(px == ox + 0.5f && py == oy + 0.5f, "rot %u centre of %u,%u", rot, x, y);
            }
        for (int n : hit)
            CHECK(n == 1, "rot %u: a permutation", rot);
        // A rectangle: its corners' pixels.
        const Rect a{ 1, 1, 4, 2 };
        const Rect b = RotateRect(rot, W, H, a);
        CHECK(b.w == a.h && b.h == a.w, "rot %u: sides swapped", rot);
        uint32_t cx, cy;
        RotatePixel(rot, W, H, uint32_t(a.x), uint32_t(a.y), cx, cy);
        CHECK(int32_t(cx) >= b.x && int32_t(cx) < b.x + int32_t(b.w) && int32_t(cy) >= b.y && int32_t(cy) < b.y + int32_t(b.h), "rot %u corner", rot);
    }
    CHECK(RotateRect(0, 7, 4, { 1, 2, 3, 1 }) == (Rect{ 1, 2, 3, 1 }), "not turned: as it was");
    // The vertex shader turns clip (x, y) the way the pixels go: at one turn
    // the landscape picture's left edge (x -1) becomes the image's top (y -1)
    // and its top (y -1) the image's right (x +1): (-y, x).
    const std::string vs = RotatedFullscreenVsGlsl();
    CHECK(vs.find("kSbRot == 1 ? vec2(-c.y, c.x) : kSbRot == 3 ? vec2(c.y, -c.x) : c") != std::string::npos, "the corners");
    CHECK(vs.find("uv = p;") != std::string::npos && vs.find("layout(constant_id = 0) const int kSbRot") != std::string::npos, "uv as before");
    // pixel (x, y) -> (H - 1 - y, x): its left edge x = 0 lands on y' = 0, its top y = 0 on x' = H - 1 (the right).
    {
        uint32_t ox, oy;
        RotatePixel(1, 7, 4, 0, 0, ox, oy);
        CHECK(ox == 3 && oy == 0, "one turn: the top-left pixel to the top-right");
        RotatePixel(3, 7, 4, 0, 0, ox, oy);
        CHECK(ox == 0 && oy == 6, "three turns: the top-left pixel to the bottom-left");
    }
    // The fragment shader's coordinates turned back: sbLandscape of the
    // turned pixel's centre is the landscape pixel's centre (modelled here).
    for (uint32_t rot : { 1u, 3u })
    {
        const float W = 2340, H = 1080;
        for (uint32_t y : { 0u, 1u, 539u, 1079u })
            for (uint32_t x : { 0u, 1u, 1169u, 2339u })
            {
                uint32_t ox, oy;
                RotatePixel(rot, uint32_t(W), uint32_t(H), x, y, ox, oy);
                const float fx = ox + 0.5f, fy = oy + 0.5f;
                const float lx = rot == 1 ? fy : W - fy, ly = rot == 1 ? H - fx : fx;  // FragCoordGlsl's sbLandscape
                CHECK(lx == x + 0.5f && ly == y + 0.5f, "rot %u: %u,%u back", rot, x, y);
            }
    }
    const std::string fs = FragCoordGlsl("#version 460\nlayout(location = 0) out vec4 c;\nvoid main() { ivec2 ip = ivec2(gl_FragCoord.xy); c = vec4(gl_FragCoord.xy, 0, 1); }\n");
    CHECK(fs.find("ivec2(sbLandscape(gl_FragCoord.xy))") != std::string::npos && fs.find("vec4(sbLandscape(gl_FragCoord.xy), 0, 1)") != std::string::npos,
        "every gl_FragCoord.xy read turned back");
    CHECK(fs.find("vec2 sbLandscape(vec2 fc) { return kSbRot == 1 ? vec2(fc.y, float(kSbH) - fc.x) : kSbRot == 3 ? vec2(float(kSbW) - fc.y, fc.x) : fc; }") <
        fs.find("void main()"), "declared before main");
    const std::string tone = FragCoordGlsl("void scaleMain() { gl_FragCoord.xy; }\nvoid main() { scaleMain(); }\n");
    CHECK(tone.find("sbLandscape") < tone.find("void scaleMain()"), "a tone variant: before scaleMain");
    CHECK(FragCoordGlsl("void f() {}").empty(), "no main: empty");
}

static void TestProbes()
{
    const std::string a = MediumFloats("#version 460\n#extension GL_EXT_samplerless_texture_functions : require\n\nlayout(location = 0) out vec4 o;\n");
    CHECK(a == "#version 460\n#extension GL_EXT_samplerless_texture_functions : require\nprecision mediump float;\n\nlayout(location = 0) out vec4 o;\n",
        "after the last #extension");
    CHECK(MediumFloats("#version 460\nvoid main() {}\n") == "#version 460\nprecision mediump float;\nvoid main() {}\n", "after #version");
    CHECK(MediumFloats("void main() {}") == "void main() {}", "neither: unchanged");
    // The pairs: ss ss msaa msaa ss ss after the first frame.
    const int want[8] = { 0, 1, 1, 2, 2, 1, 1, 0 };
    for (uint64_t k = 0; k < 8; k++)
        CHECK(CubePairMode(4950, 4950 + k) == want[k], "frame %llu", (unsigned long long)(4950 + k));
    CHECK(CubePairMode(4950, 100) == 0 && CubePairMode(0, 1) == 1 && CubePairMode(0, 3) == 2, "outside, and from frame 0");
}

static void TestConstRing()
{
    // A translated shader's reads of the constants block: each made a ring
    // read of the same vec4 (u.c: 0, u.fetch: 512, u.bools: 560, u.loops:
    // 562), the two functions after the push constants' block.
    const std::string in = "layout(std140, set = 0, binding = 1) uniform XenosConstants { vec4 c[512]; uvec4 fetch[48]; } u;\n"
                           "layout(push_constant) uniform DrawConstants { uint psConstBase; uint constRing; } pc;\n"
                           "uint fetchDword(uint i) { return u.fetch[i >> 2][i & 3u]; }\n"
                           "bool boolConst(uint i) { return ((u.bools[i >> 7][(i >> 5) & 3u] >> (i & 31u)) & 1u) != 0u; }\n"
                           "void main() { vec4 a = u.c[pc.psConstBase + 3u].xyzw; uint l = u.loops[1u][2u]; vec4 m = menu.c[1]; float x = a[r[1]]; }\n";
    const std::string out = RingConstantsGlsl(in);
    CHECK(!out.empty(), "made");
    CHECK(out.find("sbRingC(uint(pc.psConstBase + 3u)).xyzw") != std::string::npos, "u.c");
    CHECK(out.find("sbRingU(512u + uint(i >> 2), uint(i & 3u))") != std::string::npos, "u.fetch");
    CHECK(out.find("sbRingU(560u + uint(i >> 7), uint((i >> 5) & 3u))") != std::string::npos, "u.bools");
    CHECK(out.find("sbRingU(562u + uint(1u), uint(2u))") != std::string::npos, "u.loops");
    CHECK(out.find("menu.c[1]") != std::string::npos && out.find("a[r[1]]") != std::string::npos, "other brackets left alone");
    CHECK(out.find(" u.c[") == std::string::npos && out.find(" u.fetch[") == std::string::npos && out.find("(u.bools[") == std::string::npos, "no block reads left");
    CHECK(out.find("} pc;\nvec4 sbRingC(uint i) { uint w = (pc.constRing >> 2) + i * 4u;") != std::string::npos, "the functions after pc");
    CHECK(RingConstantsGlsl("void main() { vec4 a = u.c[1]; }").empty(), "no push constants: empty");
    CHECK(ReadsConstantBlock(in) && !ReadsConstantBlock("#version 460\nvoid main()\n{\n}\n"), "the empty pixel shader reads none");
    CHECK(RingConstantsGlsl("} pc;\nvoid main() { vec4 a = u.c[1; }").empty(), "an open bracket: empty");
}

static std::string ReadFile(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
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
    TestHoldsDue();
    TestRingSlot();
    TestWhyNames();
    TestPreRotate();
    TestProbes();
    TestConstRing();
    if (argc >= 3)
    {
        const std::string renderer = ReadFile(argv[1]), presenter = ReadFile(argv[2]), ui = argc >= 4 ? ReadFile(argv[3]) : std::string();
        CHECK(!renderer.empty() && !presenter.empty(), "the sources");
        const auto names = { "tiler2.h", "gpu::tiler2::", "NFSMW_SUBMIT_HOLD", "NFSMW_RING_SLOT", "s_ringSlot", "s_submitHold", "s_dueHeld",
            "Tiler2OnSwap", "ProfileSubmitWhy", "s_profileWhyLast", "NFSMW_CUBE_PAIRS", "CubePairs", "s_cubePairs", "NFSMW_FP16_PROBE",
            "s_fp16Probe", "NFSMW_PRE_ROTATE", "PreRotate", "s_preRotate", "NFSMW_CONST_RING", "s_constRing", "ConstRingGlsl" };
        CHECK(OffAndroidUses(renderer, names, "renderer.cpp") == 0, "renderer.cpp: every use on Android only");
        CHECK(OffAndroidUses(presenter, names, "presenter.cpp") == 0, "presenter.cpp: every use on Android only");
        if (argc >= 4)
        {
            CHECK(!ui.empty(), "ui.cpp");
            CHECK(OffAndroidUses(ui, { "tiler2.h", "gpu::tiler2::", "TurnDrawData", "SetTurn", "s_turn" }, "ui.cpp") == 0, "ui.cpp: every use on Android only");
        }
        // The presenter turns what it draws into the swapchain only through
        // PreRotateRect / PreRotateViewport, its pipelines through
        // MakeScalePipeline, and leaves the swapchain unturned without the switch.
        CHECK(presenter.find("PreRotation(s_preRotate && !s_swapHdr, uint32_t(caps.currentTransform))") != std::string::npos, "the switch and SDR only");
        CHECK(renderer.find("#include \"tiler2.h\"") != std::string::npos, "renderer.cpp includes it");
        // The idle loop's submit is held only where SubmitIfDue's age rule
        // would have sent it, and the ring's fill is its only other use.
        CHECK(renderer.find("gpu::tiler2::HoldsDue(") != std::string::npos && renderer.find("const bool full = offset + size > s_ringSlotFill;") != std::string::npos,
            "the two uses");
    }
    else
        printf("  (no sources given: the source checks skipped)\n");
    if (g_failures)
    {
        printf("tiler2_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("tiler2_test: all passed\n");
    return 0;
}

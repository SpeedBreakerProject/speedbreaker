// Tests for gpu::cptune (runtime/gpu/cp_tune.h, Android's cheaper command
// processor work a draw) and gpu::cpstats (runtime/gpu/cp_stats.h, the
// NFSMW_CP_STATS diagnostic): the NEON index search and conversion give what
// the one-at-a-time rule gives (every endian mode, 16- and 32-bit, restart on
// and off, every count up to 300 and some long ones, at every alignment the
// guest's buffers have); the texture slots are visited in the 96-slot loop's
// order; schedstat lines parse. renderer.cpp and command_processor.cpp are
// read to check that the headers and every use of them are on Android only.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/cp_tune_test.cpp -o build/cp_tune_test
//   build/cp_tune_test runtime/gpu/renderer.cpp runtime/gpu/command_processor.cpp
#include <gpu/cp_stats.h>
#include <gpu/cp_tune.h>
#include <gpu/index_binding.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <cstdio>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

using namespace gpu::cptune;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void TestLevels()
{
    // A switch's level for a frame: alt is off in even 120-frame windows and on in odd ones (read once a frame).
    setenv("NFSMW_CP_INDEX_BASE", "alt", 1);
    setenv("NFSMW_CP_TEXTURE_BITS", "1", 1);
    setenv("NFSMW_CP_NEON_INDICES", "0", 1);
    OnFrame(0);
    CHECK(!g_on.indexBase && g_on.textureBits && !g_on.neonIndices, "window 0");
    OnFrame(119);
    CHECK(!g_on.indexBase, "still window 0");
    OnFrame(120);
    CHECK(g_on.indexBase && g_on.textureBits, "window 1");
    OnFrame(240);
    CHECK(!g_on.indexBase, "window 2");
}

static void TestHasU16()
{
    std::mt19937 rng(7);
    uint64_t cases = 0;
    for (uint32_t n = 0; n <= 300; n++)
        for (int trial = 0; trial < 6; trial++)
        {
            std::vector<uint16_t> v(n + 8);
            for (auto& x : v)
                x = uint16_t(rng() % 0xFFFF);  // never 0xFFFF
            const uint32_t off = trial % 4;    // 2-byte steps: every alignment a 16-bit index buffer has
            if (trial >= 2 && n)
                v[off + rng() % n] = 0xFFFF;
            const uint16_t* p = v.data() + off;
            const bool want = std::find(p, p + n, uint16_t(0xFFFF)) != p + n;
            CHECK(HasU16(p, n, 0xFFFF) == want, "n %u trial %d", n, trial);
            cases++;
        }
    // A value only past the end is not found.
    std::vector<uint16_t> v(100, 1);
    v[64] = 0xFFFF;
    CHECK(!HasU16(v.data(), 64, 0xFFFF) && HasU16(v.data(), 65, 0xFFFF), "the end is the end");
    printf("  HasU16: %llu cases\n", (unsigned long long)cases);
}

static void TestConvert()
{
    std::mt19937 rng(11);
    uint64_t cases = 0, indices = 0;
    std::vector<uint32_t> counts;
    for (uint32_t n = 0; n <= 300; n++)
        counts.push_back(n);
    for (uint32_t n : { 1000u, 4095u, 4096u, 65537u })
        counts.push_back(n);
    for (uint32_t count : counts)
        for (int is32 = 0; is32 < 2; is32++)
            for (uint32_t endian = 0; endian < 4; endian++)
                for (int out16 = 0; out16 < 2; out16++)
                    for (int restart = 0; restart < 2; restart++)
                    {
                        if (is32 && out16)
                            continue;  // 32-bit indices are never written as 16-bit
                        const size_t bytes = size_t(count) * (is32 ? 4 : 2);
                        // Source at 4 (32-bit) or 2 (16-bit) bytes past a 16-byte boundary, and values that
                        // hit the reset index now and then.
                        std::vector<uint8_t> srcBuf(bytes + 32);
                        uint8_t* src = srcBuf.data() + (is32 ? 4 : 2);
                        const uint32_t reset = is32 ? 0xFFFFFFu : (count % 3 == 0 ? 0xFFFFu : 0x1234u);
                        for (size_t i = 0; i < bytes; i++)
                            src[i] = uint8_t(rng());
                        if (count && restart)
                            for (uint32_t k = 0; k < 1 + count / 50; k++)
                            {
                                const uint32_t i = rng() % count;
                                // a raw value that swaps to the reset index in this mode
                                if (is32)
                                {
                                    // Swap32 is its own inverse in every mode.
                                    const uint32_t w = reset | (uint32_t(rng() & 0xFF) << 24), raw = Swap32(w, endian);
                                    memcpy(src + size_t(i) * 4, &raw, 4);
                                }
                                else
                                {
                                    uint16_t r = uint16_t(reset);
                                    if (endian == 1 || endian == 2)
                                        r = __builtin_bswap16(r);
                                    memcpy(src + size_t(i) * 2, &r, 2);
                                }
                            }
                        const size_t outBytes = size_t(count) * (out16 ? 2 : 4) + 16;
                        std::vector<uint8_t> want(outBytes, 0xAB), got(outBytes, 0xAB);
                        ConvertIndicesRef(want.data(), src, is32, endian, count, out16, restart, reset);
                        ConvertIndicesNeon(got.data(), src, is32, endian, count, out16, restart, reset);
                        CHECK(want == got, "count %u is32 %d endian %u out16 %d restart %d", count, is32, endian, out16, restart);
                        cases++;
                        indices += count;
                    }
    printf("  ConvertIndicesNeon: %llu cases, %llu indices, all equal to ConvertIndicesRef\n", (unsigned long long)cases,
        (unsigned long long)indices);
}

static void TestRefRule()
{
    // The rule, by hand: 16-bit 8in16 swaps, 16in32 keeps; 32-bit 8in32 swaps and keeps 24 bits; restart maps.
    const uint8_t s16[4] = { 0x12, 0x34, 0xFF, 0xFF };
    uint8_t d16[8];
    ConvertIndicesRef(d16, s16, false, 1, 2, true, false, 0);
    uint16_t a, b;
    memcpy(&a, d16, 2);
    memcpy(&b, d16 + 2, 2);
    CHECK(a == 0x1234 && b == 0xFFFF, "8in16 swaps each index");
    ConvertIndicesRef(d16, s16, false, 3, 2, true, false, 0);
    memcpy(&a, d16, 2);
    CHECK(a == 0x3412, "16in32 keeps the bytes");
    uint8_t d32[8];
    ConvertIndicesRef(d32, s16, false, 1, 2, false, true, 0xFFFF);
    uint32_t x, y;
    memcpy(&x, d32, 4);
    memcpy(&y, d32 + 4, 4);
    CHECK(x == 0x1234 && y == 0xFFFFFFFFu, "restart maps the reset index to ~0");
    const uint8_t s32[4] = { 0xAA, 0x01, 0x02, 0x03 };
    ConvertIndicesRef(d32, s32, true, 2, 1, false, false, 0);
    memcpy(&x, d32, 4);
    CHECK(x == 0x00010203u, "8in32 swaps, 24 bits kept: %08X", x);
}

static void TestSlots()
{
    std::mt19937 rng(5);
    for (int t = 0; t < 2000; t++)
    {
        const uint32_t masks[3] = { uint32_t(rng()) & uint32_t(rng()), t % 3 ? 0u : uint32_t(rng()), t % 5 ? uint32_t(rng()) & 0x10101u : ~0u };
        std::vector<uint32_t> want, got;
        for (uint32_t d = 0; d < 3; d++)
            for (uint32_t n = 0; n < 32; n++)
                if ((masks[d] >> n) & 1)
                    want.push_back(d * 32 + n);
        ForEachSlot(masks, [&](uint32_t d, uint32_t n) { got.push_back(d * 32 + n); });
        CHECK(want == got, "trial %d", t);
    }
}

static void TestSwapWords()
{
    std::mt19937 rng(3);
    for (uint32_t n = 0; n <= 200; n++)
        for (uint32_t off = 0; off < 4; off++)
        {
            std::vector<uint8_t> src(n * 4 + 8);
            for (auto& b : src)
                b = uint8_t(rng());
            std::vector<uint32_t> want(n + 2, 0x5A5A5A5Au), got(n + 2, 0x5A5A5A5Au);
            SwapWordsRef(want.data(), src.data() + off, n);
            SwapWordsNeon(got.data(), src.data() + off, n);
            CHECK(want == got, "n %u offset %u", n, off);
        }
    const uint8_t be[4] = { 0x12, 0x34, 0x56, 0x78 };
    uint32_t v = 0;
    SwapWordsNeon(&v, be, 1);
    CHECK(v == 0x12345678u, "big-endian in, host order out");
}

static void TestMinMax()
{
    std::mt19937 rng(13);
    for (uint32_t n = 1; n <= 300; n++)
        for (int swap = 0; swap < 2; swap++)
        {
            std::vector<uint16_t> v(n);
            for (auto& x : v)
                x = uint16_t(rng());
            uint32_t lo = 0, hi = 0, wl = 0xFFFF, wh = 0;
            for (uint16_t x : v)
            {
                const uint32_t y = swap ? __builtin_bswap16(x) : x;
                wl = std::min(wl, y);
                wh = std::max(wh, y);
            }
            MinMaxU16(v.data(), n, swap != 0, lo, hi);
            CHECK(lo == wl && hi == wh, "n %u swap %d: %u..%u, want %u..%u", n, swap, lo, hi, wl, wh);
        }
}

static void TestFirstIndex()
{
    // Indices at a 256-aligned ring offset: a whole number of them past the ring's start.
    for (uint64_t off : { 0ull, 256ull, 4096ull * 3 + 512, 16ull * 1024 * 1024 * 11 + 256, 224ull * 1024 * 1024 - 256 })
    {
        CHECK(uint64_t(gpu::indices::First(off, true)) * 2 == off, "16-bit at %llu", (unsigned long long)off);
        CHECK(uint64_t(gpu::indices::First(off, false)) * 4 == off, "32-bit at %llu", (unsigned long long)off);
    }
}

static void TestCopyTable()
{
    CopyTable& t = g_copies;
    const uint64_t sub = 7;
    CHECK(t.Find(0x1000, 256, sub) == ~uint64_t(0), "empty");
    t.Note(0x1000, 256, sub, 4096);
    CHECK(t.Find(0x1000, 256, sub) == 4096, "found in the same submission with no release since");
    CHECK(t.Find(0x1000, 512, sub) == ~uint64_t(0) && t.Find(0x1004, 256, sub) == ~uint64_t(0), "only the same range");
    CHECK(t.Find(0x1000, 256, sub + 1) == ~uint64_t(0), "not in another submission");
    Release();
    CHECK(t.Find(0x1000, 256, sub) == ~uint64_t(0), "not after a release");
    t.Note(0x1000, 256, sub, 8192);
    CHECK(t.Find(0x1000, 256, sub) == 8192, "the newest copy");
    // Two ranges in one slot: the later one replaces the earlier (a miss, never a wrong hit).
    uint32_t b2 = 0x2000;
    while (CopyTable::Slot(b2, 256) != CopyTable::Slot(0x1000, 256))
        b2 += 16;
    t.Note(b2, 256, sub, 12288);
    CHECK(t.Find(0x1000, 256, sub) == ~uint64_t(0) && t.Find(b2, 256, sub) == 12288, "a slot holds one range");
}

static void TestStaticTable()
{
    // Slots spread: a few thousand ranges 4 KB apart and of a few sizes collide little.
    std::vector<uint32_t> used(StaticTable::kSize, 0);
    uint32_t collisions = 0, n = 0;
    for (uint32_t i = 0; i < 3000; i++)
        for (uint32_t size : { 256u, 4096u, 9984u })
        {
            const uint32_t slot = StaticTable::Slot(0x0A000000u + i * 4096u + (i % 7) * 64u, size);
            collisions += used[slot]++ ? 1 : 0;
            n++;
        }
    CHECK(collisions * 100 < n * 20, "%u of %u ranges share a slot", collisions, n);
    printf("  static table: %u of %u ranges share a slot\n", collisions, n);
}

static void TestStats()
{
    gpu::cpstats::Sched s;
    CHECK(gpu::cpstats::ParseSched("43534301414 1103571563 135291\n", s) && s.run == 43534301414ull && s.delay == 1103571563ull && s.slices == 135291,
        "a schedstat line");
    CHECK(!gpu::cpstats::ParseSched("12 x", s) && !gpu::cpstats::ParseSched(nullptr, s), "not one");
    std::vector<gpu::cpstats::ThreadTimes> last = { { 1, "nfsmw-cp", { 1000000, 0, 1 } }, { 2, "nfsmw-main", { 0, 0, 0 } } };
    std::vector<gpu::cpstats::ThreadTimes> now = { { 1, "nfsmw-cp", { 121000000, 1200000, 3 } }, { 2, "nfsmw-main", { 240000000, 0, 9 } },
        { 3, "g2", { 12000000, 0, 1 } } };
    gpu::cpstats::Sched cp{}, main{};
    const std::string text = gpu::cpstats::ThreadsText(now, last, 120.0, 2, &cp, 1, &main);
    CHECK(cp.run == 120000000 && cp.delay == 1200000 && main.run == 240000000, "deltas by tid");
    CHECK(text == "all 3.10 ms, nfsmw-main 2.00 (0.00), nfsmw-cp 1.00 (0.01)", "the text: %s", text.c_str());
}

// A race frame's index work, timed both ways (printed, not checked: the
// machine's own figures, e.g. on the phone's cores through the Android tests).
static void TimeIndices()
{
    std::mt19937 rng(9);
    const uint32_t perDraw = 177, draws = 3700;  // the race window's 656 k indices a frame
    std::vector<uint8_t> src(size_t(perDraw) * draws * 2 + 64);
    for (auto& b : src)
        b = uint8_t(rng() % 251);  // no 0xFFFF index
    std::vector<uint8_t> dst(size_t(perDraw) * 2 + 64);
    auto now = [] { return std::chrono::steady_clock::now(); };
    auto ns = [](auto a, auto b) { return double(std::chrono::duration_cast<std::chrono::nanoseconds>(b - a).count()); };
    volatile uint32_t sink = 0;
    double t[4] = {};
    for (int rep = 0; rep < 5; rep++)
    {
        auto a = now();
        for (uint32_t d = 0; d < draws; d++)
        {
            const uint16_t* p = reinterpret_cast<const uint16_t*>(src.data() + size_t(d) * perDraw * 2);
            sink = sink + (std::find(p, p + perDraw, uint16_t(0xFFFF)) == p + perDraw);
        }
        auto b = now();
        for (uint32_t d = 0; d < draws; d++)
            sink = sink + !HasU16(reinterpret_cast<const uint16_t*>(src.data() + size_t(d) * perDraw * 2), perDraw, 0xFFFF);
        auto c = now();
        for (uint32_t d = 0; d < draws; d++)
        {
            ConvertIndicesRef(dst.data(), src.data() + size_t(d) * perDraw * 2, false, 1, perDraw, true, false, 0);
            sink = sink + dst[d % perDraw];
        }
        auto e = now();
        for (uint32_t d = 0; d < draws; d++)
        {
            ConvertIndicesNeon(dst.data(), src.data() + size_t(d) * perDraw * 2, false, 1, perDraw, true, false, 0);
            sink = sink + dst[d % perDraw];
        }
        auto f = now();
        if (rep)
        {
            t[0] += ns(a, b);
            t[1] += ns(b, c);
            t[2] += ns(c, e);
            t[3] += ns(e, f);
        }
    }
    printf("  a frame's indices (%u draws x %u): 0xFFFF search %.0f us -> %.0f us; 16-bit 8in16 conversion %.0f us -> %.0f us (one at a time -> NEON)%s\n",
        draws, perDraw, t[0] / 4e3, t[1] / 4e3, t[2] / 4e3, t[3] / 4e3, sink == 12345 ? " " : "");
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

static std::string ReadFile(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

int main(int argc, char** argv)
{
    TestLevels();
    TestHasU16();
    TestConvert();
    TestRefRule();
    TestSlots();
    TestSwapWords();
    TestFirstIndex();
    TestMinMax();
    TestCopyTable();
    TestStaticTable();
    TestStats();
    TimeIndices();
    if (argc >= 3)
    {
        const std::string renderer = ReadFile(argv[1]), cp = ReadFile(argv[2]);
        CHECK(!renderer.empty() && !cp.empty(), "the sources");
        // (The texture slots by their set bits, and the index buffer bound once, are every platform's: tests/slot_bits_test.cpp, gpu/index_binding.h.)
        const auto names = { "cp_tune.h", "cp_stats.h", "gpu::cptune", "gpu::cpstats", "cptune::", "cpstats::", "CpStatsLine",
            "NFSMW_CP_NEON_INDICES", "NFSMW_CP_STATS", "batchStart", "submitStart", "idleSubmitStart",
            "NFSMW_CP_COPY_REUSE", "copyReuse", "reuseAt", "reusedCount", "reuseSubmission", "redirectReused", "lastCopies", "NFSMW_CP_NEON_REGISTERS", "NeonRegisters", "SwapWords",
            "NFSMW_CP_CONST_REUSE", "ConstReuse", "constReuse", "ConstImage", "constImageBuilt", "s_constImage", "s_constCur", "g_constReused",
            "g_constCompared", "lastConstReused", "NFSMW_CP_STATIC_VERTICES", "StaticVertices", "staticVertices", "g_static", "StaticEntry",
            "s_shadowCopyHost", "lastGuarded", "g_on.", "OnFrame", "NFSMW_CP_NARROW_COPIES", "narrowCopy", "copyMin", "MinMaxU16", "g_narrowed", "kNarrowCopyMin" };
        CHECK(OffAndroidUses(renderer, names, "renderer.cpp") == 0, "renderer.cpp: every use on Android only");
        CHECK(OffAndroidUses(cp, names, "command_processor.cpp") == 0, "command_processor.cpp: every use on Android only");
        CHECK(renderer.find("#include \"cp_tune.h\"") != std::string::npos && cp.find("#include \"cp_stats.h\"") != std::string::npos,
            "they include them");
    }
    else
        printf("  (no sources given: the source checks skipped)\n");
    if (g_failures)
    {
        printf("cp_tune_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("cp_tune_test: all passed\n");
    return 0;
}

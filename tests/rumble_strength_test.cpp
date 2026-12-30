// Tests for Settings > Input > Vibration Strength (hid/rumble_strength.h).
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/rumble_strength_test.cpp -o build/rumble_strength_test && build/rumble_strength_test
#include <hid/rumble_strength.h>

#include <cstdio>

static int g_failures = 0;

#define CHECK(cond)                                                                 \
    do                                                                              \
    {                                                                               \
        if (!(cond))                                                                \
        {                                                                           \
            std::fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, #cond); \
            g_failures++;                                                           \
        }                                                                           \
    } while (0)

int main()
{
    using hid::rumble::Scale;
    // 100%: exactly what the game asks for (the default changes nothing).
    for (uint32_t v = 0; v <= 0xFFFF; v++)
        CHECK(Scale(uint16_t(v), 100) == v);
    // Off is 0 whatever the share; a share of nothing is nothing.
    CHECK(Scale(0, 50) == 0);
    CHECK(Scale(0xFFFF, 0) == 0);
    // Shares, rounded to the nearest.
    CHECK(Scale(0xFFFF, 50) == 32768);
    CHECK(Scale(0xFFFF, 10) == 6554);
    CHECK(Scale(1000, 30) == 300);
    CHECK(Scale(1, 50) == 1);   // 0.5 rounds up: a request never vanishes at 50%
    CHECK(Scale(1, 10) == 0);
    // Out of range: clamped.
    CHECK(Scale(0xFFFF, 150) == 0xFFFF);
    CHECK(Scale(0xFFFF, -5) == 0);
    // Each effect keeps its place against the others at every share.
    for (int p = 10; p <= 100; p += 10)
        for (uint32_t v = 1; v <= 0xFFFF; v += 97)
            CHECK(Scale(uint16_t(v - 1), p) <= Scale(uint16_t(v), p));
    // The test pulse: both motors, under a second.
    CHECK(hid::rumble::kTestLow > 0 && hid::rumble::kTestHigh > 0 && hid::rumble::kTestMs < 1000);
    // A second test starts just as the first expires, between two frames.
    using hid::rumble::UpdateTest;
    constexpr uint64_t end = 1000 + hid::rumble::kTestMs;
    constexpr uint64_t next = end + hid::rumble::kTestMs;
    uint64_t active = 0;
    CHECK(UpdateTest(1000, end, active) && active == end);
    CHECK(!UpdateTest(end - 1, end, active));
    CHECK(UpdateTest(end + 16, next, active) && active == next);
    CHECK(UpdateTest(next, next, active) && active == 0);
    CHECK(!UpdateTest(next + 1, next, active));
    CHECK(UpdateTest(next + 2, next + 100, active));
    CHECK(UpdateTest(next + 3, 0, active) && active == 0);
    if (g_failures)
    {
        std::fprintf(stderr, "rumble_strength_test: %d failure(s)\n", g_failures);
        return 1;
    }
    std::printf("rumble_strength_test: ok\n");
    return 0;
}

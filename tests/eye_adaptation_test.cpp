// Tests for game::eye_adaptation (runtime/game/eye_adaptation.h): how fast
// the picture's exposure follows the light, with the hook and without, at
// Frame Rate 60 and 30, mixed frames and slow ones; and which of the game's
// two small pictures its brightness is read from while the GPU is behind.
// From the repo root:
//   clang++ -std=c++20 -O2 -UNDEBUG -Iruntime tests/eye_adaptation_test.cpp -o build/eye_adaptation_test
//   build/eye_adaptation_test
// The game's side is simulated as sub_82223220 does it (fmadds: one rounding).
#include <game/eye_adaptation.h>

#include <cmath>
#include <cstdio>
#include <vector>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace
{
    using namespace game::eye_adaptation;

    struct Eye
    {
        float adapted = 0.13f;
        bool takeOver = true;  // as the image has it

        void Step(float measured, double frameMs, bool hooked)
        {
            const float goal = hooked && !takeOver ? Goal(adapted, measured, frameMs) : measured;
            const float difference = goal - adapted;
            if (takeOver)
                adapted = goal;
            else if (adapted < 0.06f)
                adapted = 0.06f;
            else
                adapted = float(std::fma(double(difference > 0.0f ? 0.02f : 0.015f), double(difference), double(adapted)));
            takeOver = false;
        }
    };

    double GivenMs(int vblanks) { return double(std::llround(double(vblanks) * (1000.0 / 60.0) * 65536.0)) / 65536.0; }

    // The exposure's brightness at the end of each 1/60 s, for frames of the given vblank counts: `from` first, then `to`.
    std::vector<float> Follow(const std::vector<int>& frames, float from, float to, bool hooked)
    {
        Eye eye;
        eye.Step(from, GivenMs(1), hooked);
        CHECK(eye.adapted == from, "the first step takes the measured one over whole");
        std::vector<float> out;
        for (int vb : frames)
        {
            eye.Step(to, GivenMs(vb), hooked);
            out.insert(out.end(), size_t(vb), eye.adapted);
        }
        return out;
    }

    // Seconds until half of the way is done.
    double Half(const std::vector<float>& v, float from, float to)
    {
        for (size_t i = 0; i < v.size(); i++)
            if (std::fabs(v[i] - from) >= 0.5f * std::fabs(to - from))
                return double(i + 1) / 60.0;
        return -1;
    }

    void Paces()
    {
        const std::vector<int> sixty(1200, 1), thirty(600, 2), slow(400, 3);
        std::vector<int> mixed;
        for (int i = 0; i < 900; i++)
            mixed.push_back(i % 3 == 1 ? 2 : 1);
        for (const auto& [from, to] : { std::pair(0.18f, 0.40f), std::pair(0.40f, 0.18f), std::pair(0.30f, 0.302f) })
        {
            const auto console = Follow(thirty, from, to, false), game = Follow(sixty, from, to, false), ours = Follow(sixty, from, to, true);
            CHECK(std::fabs(Half(game, from, to) - 0.5 * Half(console, from, to)) <= 0.05, "without the hook 60 fps takes half as long: %g and %g s",
                Half(game, from, to), Half(console, from, to));
            CHECK(std::fabs(Half(ours, from, to) - Half(console, from, to)) <= 1.0 / 60.0 + 1e-9, "with it as long as the 360: %g and %g s",
                Half(ours, from, to), Half(console, from, to));
            for (size_t i = 1; i < ours.size(); i += 2)  // every second picture ends with one of the 360's
                CHECK(std::fabs(ours[i] - console[i]) <= 2e-6f, "picture %zu: %.7f, the 360 %.7f", i, ours[i], console[i]);
            const auto both = Follow(mixed, from, to, true);
            CHECK(std::fabs(Half(both, from, to) - Half(console, from, to)) <= 2.0 / 60.0 + 1e-9, "pictures of 1/60 and 2/60 s mixed: %g and %g s",
                Half(both, from, to), Half(console, from, to));
            CHECK(Follow(thirty, from, to, true) == console, "at 30 fps nothing changes, to the bit");
            CHECK(Follow(slow, from, to, true) == Follow(slow, from, to, false), "slower than 30 fps: the game's step a picture, as the 360's slow frames");
            for (size_t i = 1; i < ours.size(); i++)
                CHECK(to > from ? ours[i] >= ours[i - 1] && ours[i] <= to : ours[i] <= ours[i - 1] && ours[i] >= to, "never past the goal, never back");
        }
        CHECK(std::fabs(Half(Follow(thirty, 0.18f, 0.40f, false), 0.18f, 0.40f) - 35 / 30.0) < 0.05 &&
                  std::fabs(Half(Follow(thirty, 0.40f, 0.18f, false), 0.40f, 0.18f) - 46 / 30.0) < 0.05,
            "the times the header names");
    }

    void Edges()
    {
        CHECK(Goal(0.3f, 0.3f, GivenMs(1)) == 0.3f, "no difference, no step");
        CHECK(Goal(0.3f, 0.5f, 0.0) == 0.5f && Goal(0.3f, 0.5f, -1.0) == 0.5f && Goal(0.3f, 0.5f, std::nan("")) == 0.5f, "no frame time yet: the game's own step");
        const float up = Goal(0.3f, 0.5f, GivenMs(1)), down = Goal(0.5f, 0.3f, GivenMs(1));
        CHECK(up > 0.4f && up < 0.402f && down < 0.4f && down > 0.398f, "at 60 fps a little more than half of the way there: %g and %g", up, down);
        CHECK(std::isnan(Goal(0.3f, std::nanf(""), GivenMs(1))), "a measured one that isn't a number stays one");
        // Below the game's floor its step sets the floor whatever it is handed.
        Eye eye;
        eye.takeOver = false;
        eye.adapted = 0.02f;
        eye.Step(0.5f, GivenMs(1), true);
        CHECK(eye.adapted == 0.06f, "the game's floor");
    }

    // The game's two small pictures as its end of a picture uses them
    // (sub_822234F0): the GPU is told to draw into one, then the other is
    // read. `behind`: so many pictures after its own a small picture is in
    // memory. `known`: the command processor has already come to this
    // picture's, so that one is being written; mostly it hasn't, and that
    // place still holds the one of two pictures ago.
    struct Screen
    {
        static constexpr uint32_t kSmall[2] = { 0x04E99000, 0x04E9D000 };
        Reading reading;
        int holds[2] = { -1, -1 };  // the picture each belongs to
        int last = -1;              // the last reading's
        int waits = 0;

        // The end of picture `n`: gives the picture whose brightness the exposure takes.
        int Picture(int n, int behind, bool now, bool known)
        {
            const int into = n & 1, asked = into ^ 1;
            if (known)
                holds[into] = n;
            const auto pending = [&](uint32_t target) {
                CHECK(target == kSmall[0] || target == kSmall[1], "asked about %08X", target);
                const int of = holds[target == kSmall[1]];
                return of >= 0 && n - of < behind;
            };
            switch (reading.Choose(kSmall[asked], now, pending))
            {
            case Reading::From::kAsked:
                waits += pending(kSmall[asked]);
                last = holds[asked];
                break;
            case Reading::From::kOther:
                CHECK(reading.Other() == kSmall[into], "the other one is %08X", reading.Other());
                CHECK(!pending(reading.Other()), "it's being drawn");
                last = holds[into];
                break;
            case Reading::From::kLast:
                break;
            }
            holds[into] = n;
            return last;
        }
    };

    void Readings()
    {
        // In time: the game's own choice, the picture before.
        for (const bool known : { false, true })
        {
            Screen s;
            for (int n = 0; n < 100; n++)
                CHECK(s.Picture(n, 1, false, known) == n - 1 && !s.waits, "picture %d", n);
        }
        // The one before isn't there yet: the one before that, every time,
        // and the game never waits.
        {
            Screen s;
            for (int n = 0; n < 100; n++)
            {
                const int got = s.Picture(n, 2, false, false);
                CHECK(n < 3 || got == n - 2, "picture %d: %d", n, got);
            }
            CHECK(!s.waits, "%d waits", s.waits);
        }
        // Neither is there: the last reading, and after three of them it waits.
        for (const int behind : { 3, 5 })
        {
            Screen s;
            s.Picture(0, 1, false, false), s.Picture(1, 1, false, false);
            const int expected[] = { 0, 0, 0, 4, 4, 4, 4, 8, 8, 8, 8, 12 };
            for (int i = 0; i < 12; i++)
            {
                const int got = s.Picture(2 + i, behind, false, false);
                CHECK(got == expected[i], "%d behind, picture %d: %d", behind, 2 + i, got);
            }
            CHECK(s.waits == 3, "%d waits", s.waits);
        }
        // The same when the command processor is that far already.
        {
            Screen s;
            s.Picture(0, 1, false, true), s.Picture(1, 1, false, true);
            const int expected[] = { 0, 0, 0, 4, 4, 4, 4, 8 };
            for (int i = 0; i < 8; i++)
            {
                const int got = s.Picture(2 + i, 2, false, true);
                CHECK(got == expected[i], "picture %d: %d", 2 + i, got);
            }
        }
        // The scene was cut: this very one, however long it takes.
        {
            Screen s;
            for (int n = 0; n < 10; n++)
                CHECK(s.Picture(n, 3, true, false) == n - 1, "picture %d", n);
            CHECK(s.waits == 9, "%d waits", s.waits);
            CHECK(s.Picture(10, 3, false, false) == 8, "then the last reading once more");
        }
        // Asked for the same one twice, that doesn't become the other one.
        {
            Reading r;
            const auto never = [](uint32_t) { return false; };
            const auto always = [](uint32_t) { return true; };
            const auto first = [](uint32_t target) { return target == 1; };
            CHECK(r.Choose(1, false, always) == Reading::From::kLast && r.Other() == 0, "nothing read yet: no other one");
            CHECK(r.Choose(1, false, always) == Reading::From::kLast && r.Other() == 0, "nor now");
            CHECK(r.Choose(2, false, never) == Reading::From::kAsked && r.Other() == 1, "the one before");
            CHECK(r.Choose(2, false, never) == Reading::From::kAsked && r.Other() == 1, "still");
            CHECK(r.Choose(1, false, first) == Reading::From::kOther && r.Other() == 2, "the first isn't there: the second");
            CHECK(r.Choose(1, true, first) == Reading::From::kAsked, "now: that one");
        }
        // The very first one isn't there: there's no other one to take, whatever lies at 0.
        {
            Reading r;
            const auto first = [](uint32_t target) { return target == 1; };
            CHECK(r.Choose(1, false, first) == Reading::From::kLast, "no other one yet");
        }
        // One that could be read starts the count of last readings again.
        {
            Reading r;
            bool one = false, two = false;
            const auto pending = [&](uint32_t target) { return target == 1 ? one : two; };
            r.Choose(1, false, pending), r.Choose(2, false, pending);
            one = two = true;
            for (int i = 0; i < 3; i++)
                CHECK(r.Choose(2, false, pending) == Reading::From::kLast, "%d", i);
            one = false;
            CHECK(r.Choose(2, false, pending) == Reading::From::kOther, "the other one is there");
            one = true;
            for (int i = 0; i < 3; i++)
                CHECK(r.Choose(2, false, pending) == Reading::From::kLast, "three more, %d", i);
            CHECK(r.Choose(2, false, pending) == Reading::From::kAsked, "then it waits");
        }
        static_assert(kSmallPictureBytes == 0x4000);
        // How bright: the last byte of each pixel, and only that; whatever the
        // game's own way gives, float by float (eight sums of every eighth
        // group of four pixels, added up at the end).
        std::vector<uint8_t> picture(kSmallPictureBytes, 0xFF);
        CHECK(Brightness(picture.data()) == 255.0f / 256.0f, "white: %g", Brightness(picture.data()));
        for (uint32_t i = 3; i < kSmallPictureBytes; i += 4)
            picture[i] = 0;
        CHECK(Brightness(picture.data()) == 0.0f, "nothing in the last bytes: %g", Brightness(picture.data()));
        uint32_t random = 1;
        for (int run = 0; run < 200; run++)
        {
            for (uint8_t& b : picture)
                b = uint8_t((random = random * 1664525 + 1013904223) >> (run % 2 ? 24 : 27));
            float lanes[4] = {};
            for (uint32_t i = 0; i < kSmallPictureBytes; i += 128)
                for (uint32_t lane = 0; lane < 4; lane++)
                {
                    float part = 0;
                    for (uint32_t v = 0; v < 8; v++)
                        part += float(picture[i + v * 16 + lane * 4 + 3]);
                    lanes[lane] += part;
                }
            const float game = (lanes[3] + lanes[2] + lanes[1] + lanes[0]) * 0x1p-20f;
            CHECK(Brightness(picture.data()) == game, "run %d: %.9g, the game %.9g", run, Brightness(picture.data()), game);
        }
    }
}

int main()
{
    Paces();
    Edges();
    Readings();
    printf("%s\n", g_failures ? "eye_adaptation_test: FAILED" : "eye_adaptation_test: ok");
    return g_failures != 0;
}

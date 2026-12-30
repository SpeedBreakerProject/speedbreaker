// Tests for game::map_police (runtime/game/map_police.h): how fast the World
// Map's police cars flash, with the hook and without, at Frame Rate 60 and
// 30, mixed frames and slow ones. From the repo root:
//   clang++ -std=c++20 -O2 -UNDEBUG -Iruntime tests/map_police_test.cpp -o build/map_police_test
//   build/map_police_test
// The game's side is simulated as sub_82251B20 does it: the colour from the
// counter, then the counter on by one, from 8 back to 1.
#include <game/map_police.h>

#include <cmath>
#include <cstdio>
#include <vector>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

namespace
{
    using namespace game::map_police;

    enum Colour { Blue, Grey, Red };

    struct Icon
    {
        int count = -1;  // as made (sub_8224C120)
        Colour Step()
        {
            const Colour c = count <= 2 ? Blue : count <= 4 ? Grey : count <= 6 ? Red : Grey;
            if (++count > kTurn)
                count = 1;
            return c;
        }
    };

    double GivenMs(int vblanks) { return double(std::llround(double(vblanks) * (1000.0 / 60.0) * 65536.0)) / 65536.0; }

    // The colours one icon shows, one entry a vblank (1/60 s), for frames of the given vblank counts.
    std::vector<Colour> Shown(const std::vector<int>& frames, bool hooked)
    {
        std::vector<Colour> out;
        Icon icon;
        Pace pace;
        double clock = 0;
        for (int vb : frames)
        {
            const double ms = GivenMs(vb);
            clock += ms;
            const bool steps = pace.Steps(clock, ms);
            const int before = icon.count;
            const Colour c = icon.Step();
            if (hooked && !steps)
                icon.count = before;
            out.insert(out.end(), size_t(vb), c);
        }
        return out;
    }

    // Vblanks from one turn's first blue to the next one's, over all whole turns.
    double Turn(const std::vector<Colour>& shown)
    {
        std::vector<size_t> starts;
        for (size_t i = 1; i < shown.size(); i++)
            if (shown[i] == Blue && shown[i - 1] != Blue)
                starts.push_back(i);
        return starts.size() < 2 ? 0 : double(starts.back() - starts.front()) / double(starts.size() - 1);
    }

    void Paces()
    {
        const std::vector<int> sixty(600, 1), thirty(300, 2);
        CHECK(Turn(Shown(thirty, false)) == 16, "the 360: a turn is 8 frames of 2/60 s, got %g", Turn(Shown(thirty, false)));
        CHECK(Turn(Shown(sixty, false)) == 8, "without the hook at 60 fps: half of it, got %g", Turn(Shown(sixty, false)));
        CHECK(Turn(Shown(sixty, true)) == 16, "with it at 60 fps: the 360's, got %g", Turn(Shown(sixty, true)));
        CHECK(Shown(thirty, true) == Shown(thirty, false), "at 30 fps nothing changes, picture by picture");
        std::vector<int> mixed;
        for (int i = 0; i < 600; i++)
            mixed.push_back(i % 5 == 2 ? 2 : 1);
        CHECK(std::fabs(Turn(Shown(mixed, true)) - 16) <= 1.5, "frames of 1/60 and 2/60 s mixed: near the 360's, got %g", Turn(Shown(mixed, true)));
        const std::vector<int> slow(200, 3);
        CHECK(Shown(slow, true) == Shown(slow, false), "a machine too slow for 30 fps: a step a frame, as the 360's slow frames");
        for (const auto& frames : { sixty, thirty, mixed, slow })
        {
            const std::vector<Colour> s = Shown(frames, true);
            for (size_t i = 1; i < s.size(); i++)
                CHECK(s[i] == s[i - 1] || s[i] == Grey || s[i - 1] == Grey, "blue and red with grey between them, as the game has it");
        }
    }

    void Together()
    {
        // Three icons, one of them made later: one answer a frame for all.
        Pace pace;
        double clock = 0;
        int steps = 0;
        for (int i = 0; i < 600; i++)
        {
            clock += GivenMs(1);
            const bool a = pace.Steps(clock, GivenMs(1)), b = pace.Steps(clock, GivenMs(1)), c = i < 100 || pace.Steps(clock, GivenMs(1)) == a;
            CHECK(a == b && c, "frame %d: the same answer for every icon", i);
            steps += a;
        }
        CHECK(steps == 300, "600 frames at 60 fps: 300 steps, got %d", steps);
        // No frame time handed yet: the game's own step.
        Pace fresh;
        CHECK(fresh.Steps(0, 0) && fresh.Steps(0, 0), "before the first frame");
        // The map closed for a minute and opened again: no steps to catch up.
        clock += 60000;
        int after = 0;
        for (int i = 0; i < 60; i++)
            after += pace.Steps(clock += GivenMs(1), GivenMs(1));
        CHECK(after == 30, "a second after a minute without the map: 30 steps, got %d", after);
    }
}

int main()
{
    Paces();
    Together();
    printf("%s\n", g_failures ? "map_police_test: FAILED" : "map_police_test: ok");
    return g_failures != 0;
}

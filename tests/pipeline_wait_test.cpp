// Tests for gpu::pipeline_wait (runtime/gpu/pipeline_wait.h): how long a draw
// waits for a pipeline still compiling. The rule by itself, then a race's
// start as a model (a command processor that waits or skips, worker threads
// that compile, slower beside the running game): with everything cached, and
// with nothing cached on a Mac, a phone and a slow laptop. And when the note
// over a picture standing still comes and goes, with the waits measured on
// each machine. renderer.cpp is read to check it uses both.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/pipeline_wait_test.cpp -o build/pipeline_wait_test
//   build/pipeline_wait_test runtime/gpu/renderer.cpp
#include <gpu/pipeline_wait.h>

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

using namespace gpu::pipeline_wait;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

// Frames the game draws, by their draw calls (from its logs).
constexpr uint64_t kMovie = 6, kLoadingText = 58, kRaceLoading = 82, kLightestMenu = 394, kWorld = 900;

static void TestRule()
{
    // Boot: in full, whatever the frames are.
    Rule boot(kFrameUs, kLoadingDraws);
    for (uint64_t f = 0; f < kFrames; f++)
    {
        CHECK(boot.BudgetUs(f, false) < 0 && boot.BudgetUs(f, true) < 0, "frame %llu of boot", (unsigned long long)f);
        boot.OnSwap(f, kWorld);
    }
    // Then a frame's draws share a short wait; one that outlasted it isn't waited for again.
    uint64_t f = kFrames;
    CHECK(boot.BudgetUs(f, false) == kFrameUs && boot.BudgetUs(f, true) == 0, "a frame's wait: %lld", (long long)boot.BudgetUs(f, false));
    boot.Waited(2000);
    CHECK(boot.BudgetUs(f, false) == kFrameUs - 2000, "what is left of it");
    boot.Waited(2000);
    CHECK(boot.BudgetUs(f, false) == 0, "used up: 0, not in full (%lld)", (long long)boot.BudgetUs(f, false));
    // Menus and the world never open a longer one.
    for (uint64_t draws : { kLoadingDraws, kLightestMenu, kWorld })
    {
        boot.OnSwap(f++, draws);
        CHECK(boot.BudgetUs(f, false) == kFrameUs && boot.BudgetUs(f, true) == 0, "after %llu draws", (unsigned long long)draws);
    }
    // A movie, a loading screen: in full for 2 s after the last, however much
    // was waited already.
    for (uint64_t draws : { uint64_t(0), kMovie, kLoadingText, kRaceLoading, kLoadingDraws - 1 })
    {
        const uint64_t last = f;
        boot.OnSwap(f++, draws);
        for (; f < last + kFrames; f++)
        {
            CHECK(boot.BudgetUs(f, true) < 0, "frame %llu after %llu draws", (unsigned long long)(f - last), (unsigned long long)draws);
            boot.Waited(60'000'000);
            CHECK(boot.BudgetUs(f, false) < 0, "a minute waited");
            boot.OnSwap(f, kWorld);
        }
        CHECK(boot.BudgetUs(f, false) == kFrameUs && boot.BudgetUs(f, true) == 0, "2 s later: %lld", (long long)boot.BudgetUs(f, false));
        f += kFrames;
        boot.OnSwap(f++, kWorld);
    }
    // NFSMW_LOADING_DRAWS=64: as before v0.2.9.
    Rule before(kFrameUs, 64);
    for (f = 0; f < kFrames; f++)
        before.OnSwap(f, kWorld);
    before.OnSwap(f++, kRaceLoading);
    CHECK(before.BudgetUs(f, false) == kFrameUs, "before v0.2.9 a race's loading screen opened nothing");
    // NFSMW_PIPELINE_WAIT_US.
    Rule longer(9000, kLoadingDraws);
    for (f = 0; f < kFrames; f++)
        longer.OnSwap(f, kWorld);
    CHECK(longer.BudgetUs(f, false) == 9000, "another wait a frame");
}

// A race's start: 100 frames of its loading screen, then the race, whose
// first frame needs all of `pipelines` (compile time in us each, in the order
// they are drawn with). The command processor asks for each in turn; `workers`
// compile what is queued, in order, `beside` times slower while the game runs
// than while it waits. A frame's other work takes 16 ms.
struct Start
{
    int64_t firstFrameUs = 0;  // how long the race's first frame waited
    int64_t readyUs = 0;       // when the first complete one was done
    int incomplete = 0;        // frames with draws missing
};
static Start RaceStart(uint64_t loadingDraws, const std::vector<int64_t>& pipelines, int workers, double beside)
{
    Rule rule(kFrameUs, loadingDraws);
    uint64_t f = 0;
    for (; f < 500; f++)
        rule.OnSwap(f, kWorld);
    for (int i = 0; i < 100; i++)
        rule.OnSwap(f++, kRaceLoading);
    struct Job { double leftUs; bool queued = false, outlasted = false, there = false; };
    std::vector<Job> jobs;
    for (int64_t us : pipelines)
        jobs.push_back({ double(us) });
    double now = 0;
    // Up to `us` pass, or until `until` is compiled: the first `workers` queued jobs get on.
    auto pass = [&](double us, double slower, const Job* until) {
        while (us > 0 && !(until && until->leftUs <= 0))
        {
            std::vector<Job*> busy;
            for (Job& j : jobs)
                if (j.queued && j.leftUs > 0 && busy.size() < size_t(workers))
                    busy.push_back(&j);
            double step = us;
            for (Job* j : busy)
                step = std::min(step, j->leftUs * slower);
            for (Job* j : busy)
                j->leftUs = j->leftUs - step / slower < 1e-3 ? 0 : j->leftUs - step / slower;
            now += step;
            us -= step;
        }
    };
    Start s;
    for (int frame = 0; frame < 20000; frame++, f++)
    {
        int skipped = 0;
        const double frameStart = now;
        for (Job& j : jobs)
        {
            if (j.there)
                continue;
            j.queued = true;
            const int64_t budget = rule.BudgetUs(f, j.outlasted);
            const double from = now;
            pass(budget < 0 ? 1e12 : double(budget), 1, &j);
            if (budget >= 0)
                rule.Waited(int64_t(now - from));
            j.there = j.leftUs <= 0;
            j.outlasted |= !j.there && budget > 0;
            skipped += !j.there;
        }
        if (frame == 0)
            s.firstFrameUs = int64_t(now - frameStart);
        s.incomplete += skipped > 0;
        if (!skipped)
        {
            s.readyUs = int64_t(now);
            break;
        }
        pass(16'667, beside, nullptr);
        rule.OnSwap(f, kWorld);
    }
    return s;
}

static void TestRaceStart()
{
    const std::vector<int64_t> cached(25, 5000), mac(56, 12000), phone(84, 57000), laptop(86, 230000);
    struct Device { const char* name; const std::vector<int64_t>& pipelines; int workers; double beside; double firstS; int before; };
    for (const Device& d : { Device{ "cached, a phone", cached, 2, 1, 0.13, 1 },   // an eighth of a second, and complete
             Device{ "a Mac, nothing cached", mac, 4, 4, 0.7, 20 },
             Device{ "a phone, nothing cached", phone, 2, 1.5, 4.8, 100 },
             Device{ "a slow laptop, nothing cached", laptop, 2, 3, 19.8, 1000 } })  // Intel's UHD 620 on Windows
    {
        const Start s = RaceStart(kLoadingDraws, d.pipelines, d.workers, d.beside), before = RaceStart(64, d.pipelines, d.workers, d.beside);
        CHECK(s.incomplete == 0 && s.firstFrameUs <= int64_t(d.firstS * 1e6), "%s: %d incomplete pictures, the first after %.2f s", d.name,
            s.incomplete, s.firstFrameUs / 1e6);
        CHECK(before.incomplete >= d.before, "%s, before v0.2.9: %d incomplete pictures", d.name, before.incomplete);
        printf("  %s: complete after %.2f s on the loading screen; before v0.2.9 %d incomplete pictures over %.2f s\n", d.name,
            s.readyUs / 1e6, before.incomplete, before.readyUs / 1e6);
    }
}

// The note over pictures that wait in full: `gapS` of pictures that don't,
// then one that waits `waitS`, `pipelineS` a pipeline. The renderer's looks:
// every 0.25 s of a pipeline's wait and after it, and after each picture.
struct Wait { double gapS, waitS, pipelineS = 0.25; };
struct Shown { double fromS, toS; };  // since the first picture
static std::vector<Shown> Notes(const std::vector<Wait>& waits)
{
    Note note;
    std::vector<Shown> shown;
    int64_t now = 5'000'000'000, start = now, until = 0;
    auto seconds = [&](int64_t us) { return double(us - start) / 1e6; };
    auto look = [&](int64_t waited) {
        const bool up = note.Up();
        if (!note.Waiting(waited, now))
            return;
        CHECK(note.Up(), "shown and not up");
        if (!up || now >= until)  // (gone by itself and back: a blink)
            shown.push_back({ seconds(now), 0 });
        until = now + kNoteKeepUs;  // the toast's own time, from each call
    };
    auto swap = [&] {
        const bool up = note.Up();
        if (!note.Over(now))
            return;
        CHECK(up && !note.Up() && now >= until, "taken down at %.2f s", seconds(now));
        CHECK(!note.Over(now), "taken down twice");
        shown.back().toS = seconds(now);
    };
    for (const Wait& w : waits)
    {
        for (const int64_t end = now + int64_t(w.gapS * 1e6); now < end;)
        {
            now = std::min(end, now + 16'667);
            swap();
        }
        const int64_t from = now, end = now + int64_t(w.waitS * 1e6);
        while (now < end)
        {
            for (const int64_t done = std::min(end, now + int64_t(w.pipelineS * 1e6)); now < done;)
            {
                now = std::min(done, now + 250'000);
                look(now - from);
            }
        }
        swap();
    }
    for (int i = 0; i < 600; i++)
    {
        now += 16'667;
        swap();
    }
    CHECK(!note.Up(), "still up after 10 s without a wait");
    return shown;
}

static void TestNote()
{
    auto near = [](double a, double b) { return a > b - 0.3 && a < b + 0.3; };
    // The first race after installing, as measured (2026-12-23). Fast enough: no note.
    CHECK(Notes({ { 30, 0.26 }, { 60, 0.42, 0.02 }, { 0.4, 0.19, 0.02 }, { 1, 0.15, 0.02 } }).empty(), "an M1 Pro");
    CHECK(Notes({ { 1, 0.7, 0.04 }, { 90, 1.2, 0.04 }, { 0.5, 0.5, 0.04 }, { 0.5, 0.3, 0.04 } }).empty(), "a Steam Machine");
    // A phone: one note for both of its waits.
    std::vector<Shown> s = Notes({ { 60, 3.4, 0.06 }, { 0.5, 1.7, 0.06 } });
    CHECK(s.size() == 1 && near(s[0].fromS, 62) && near(s[0].toS, 65.6 + 3), "a phone: %zu notes, %.1f-%.1f s", s.size(), s.empty() ? 0 : s[0].fromS,
        s.empty() ? 0 : s[0].toS);
    // The UHD 620: one before the menus, one for the race's five waits (the
    // fourth is too short to matter).
    s = Notes({ { 40.5, 9.4, 0.4 }, { 58.3, 13.4, 0.3 }, { 0.5, 7.0, 0.5 }, { 1.2, 2.6, 0.6 }, { 0.6, 0.4 }, { 1.2, 1.4, 0.3 } });
    CHECK(s.size() == 2, "a slow laptop: %zu notes", s.size());
    if (s.size() == 2)
    {
        CHECK(near(s[0].fromS, 42.5) && near(s[0].toS, 49.9 + 3), "before the menus: %.1f-%.1f s", s[0].fromS, s[0].toS);
        CHECK(near(s[1].fromS, 110.2) && near(s[1].toS, 136.5 + 3), "the race's start: %.1f-%.1f s", s[1].fromS, s[1].toS);
    }
    // One that ends as the note comes: long enough to read it.
    s = Notes({ { 1, 2.05, 0.05 } });
    CHECK(s.size() == 1 && s[0].toS - s[0].fromS >= 3, "%zu notes, %.2f s", s.size(), s.empty() ? 0 : s[0].toS - s[0].fromS);
    // Many short compiles are one long wait; many pictures that each wait a
    // while aren't: those move.
    CHECK(Notes({ { 1, 4, 0.01 } }).size() == 1, "400 pipelines of 10 ms in a picture");
    CHECK(Notes(std::vector<Wait>(50, { 0.02, 1.9 })).empty(), "50 pictures of 1.9 s");
    // After it, a picture's short waits don't hold it up.
    std::vector<Wait> after{ { 1, 5 } };
    after.insert(after.end(), 100, { 0.02, 0.1 });
    s = Notes(after);
    CHECK(s.size() == 1 && near(s[0].toS, 6 + 3), "short waits after a long one: %zu notes, to %.1f s", s.size(), s.empty() ? 0 : s[0].toS);
    // Another long one much later: again, and only after as long.
    s = Notes({ { 1, 5 }, { 20, 1.5 }, { 20, 4 } });
    CHECK(s.size() == 2 && near(s[1].fromS, 47.5 + 2), "a later one: %zu notes", s.size());
}

// renderer.cpp asks the rule for every pipeline it doesn't have, tells it what
// it waited and each frame's draws; Asynchronous Shaders off always waits. A
// wait in full looks after the note, whose words are the approved ones.
static void TestRenderer(const char* path)
{
    std::ifstream f(path);
    std::stringstream in;
    in << f.rdbuf();
    const std::string text = in.str();
    CHECK(!text.empty(), "%s can't be read", path);
    for (const char* use : { "settings::GetBool(settings::Id::AsyncShaders) ? s_pipelineWait.BudgetUs(s_frame, job->outlasted) : -1;",
             "s_pipelineWait.Waited(", "s_pipelineWait.OnSwap(frame, s_stats.draws - s_drawsAtSwap);",
             "kPreparingNote = \"Preparing graphics for the first time. This can take a few seconds.\";",
             "ui::Toast(PreparingText(), double(gpu::pipeline_wait::kNoteKeepUs) / 1e6);",
             "while (!job->cv.wait_for(lock, std::chrono::milliseconds(250), [&] { return job->done; }))\n"
             "                        PreparingNote(SteadyNs() / 1000 - from);\n"
             "                    s_fullWaitUs = SteadyNs() / 1000 - from;\n"
             "                    PreparingNote(s_fullWaitUs);",
             "s_fullWaitUs = 0;\n        if (s_preparingNote.Up() && s_preparingNote.Over(SteadyNs() / 1000))\n            ui::WithdrawToast(PreparingText());" })
        CHECK(text.find(use) != text.npos, "not in the renderer: %s", use);
}

int main(int argc, char** argv)
{
    TestRule();
    TestRaceStart();
    TestNote();
    if (argc > 1)
        TestRenderer(argv[1]);
    printf("pipeline_wait_test: %s (%d failures)\n", g_failures ? "FAILED" : "passed", g_failures);
    return g_failures ? 1 : 0;
}

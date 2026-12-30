// Tests for gpu/pass_cut.h (GitHub #57): which submits may end a pass that the guest is still drawing. NFSMW_PASS_CUT's
// values and the device's default (whole on an Intel integrated GPU under Windows only), the windows of =alt, for every
// one of the renderer's submit reasons whether it waits, whether a waiting guest thread's request needs a submit, how long
// the idle loop holds an open pass, and when a recording whose ring slot is full goes on in the next one: the slots as a
// model, with a GPU that finishes now sooner, now later (never one written that is still in use, no pass cut). Then, given renderer.cpp, that the rules stand where the submits are made: the keep-busy ones ask, the ones something
// waits for don't, every request goes through the one question, a pass opens the guest's and a resolve ends it.
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/pass_cut_test.cpp -o build/pass_cut_test
//   build/pass_cut_test runtime/gpu/renderer.cpp
#include <gpu/pass_cut.h>

#include <cstdio>
#include <deque>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

using gpu::pass_cut::Answers;
using gpu::pass_cut::HeldUntil;
using gpu::pass_cut::kBusyHold;
using gpu::pass_cut::kMoreSlots;
using gpu::pass_cut::Mode;
using gpu::pass_cut::ModeFor;
using gpu::pass_cut::TakesNext;
using gpu::pass_cut::Waits;
using gpu::pass_cut::Whole;

static void TestMode()
{
    CHECK(ModeFor(nullptr, true) == Mode::Whole, "Intel integrated under Windows: whole");
    CHECK(ModeFor(nullptr, false) == Mode::Cut, "elsewhere: as before");
    for (bool intel : { false, true })
    {
        CHECK(ModeFor("0", intel) == Mode::Whole, "=0 anywhere (%d)", intel);
        CHECK(ModeFor("1", intel) == Mode::Cut, "=1 anywhere (%d)", intel);
        CHECK(ModeFor("alt", intel) == Mode::Alt, "=alt anywhere (%d)", intel);
        for (const char* other : { "", "2", "10", "on", "alt1", "-1" })
            CHECK(ModeFor(other, intel) == ModeFor(nullptr, intel), "\"%s\": the device's default (%d)", other, intel);
    }
    for (uint64_t frame : { 0ull, 119ull, 240ull, 359ull, 24000ull })
        CHECK(Whole(Mode::Alt, frame) && Whole(Mode::Whole, frame) && !Whole(Mode::Cut, frame), "frame %llu", (unsigned long long)frame);
    for (uint64_t frame : { 120ull, 239ull, 360ull, 24120ull })
        CHECK(!Whole(Mode::Alt, frame) && Whole(Mode::Whole, frame) && !Whole(Mode::Cut, frame), "frame %llu", (unsigned long long)frame);
}

static void TestWaits()
{
    // Nothing waits where passes may be cut, or with no guest pass open.
    for (int why = 0; why < 10; why++)
        for (bool over : { false, true })
        {
            CHECK(!Waits(false, true, why, over), "cuts allowed: %d goes at once", why);
            CHECK(!Waits(false, false, why, over), "cuts allowed, no pass: %d goes at once", why);
            CHECK(!Waits(true, false, why, over), "no guest pass open: %d goes at once", why);
        }
    // In the middle of a guest pass: the four that only keep the GPU fed.
    for (int why : { 3, 8, 9 })
        CHECK(Waits(true, true, why) && Waits(true, true, why, true), "%d waits, however long", why);
    CHECK(Waits(true, true, 4), "the idle loop's waits");
    CHECK(!Waits(true, true, 4, true), "but not for ever");
    // Something waits for these: the ring (1), Submit (2), Flush (5), a write (6), the present (7).
    for (int why : { 0, 1, 2, 5, 6, 7 })
        CHECK(!Waits(true, true, why), "%d goes at once", why);
}

static void TestAnswers()
{
    // As everywhere else, or between passes: every request is answered.
    for (uint64_t wanted : { 0ull, 6ull, 7ull, 8ull })
        CHECK(Answers(false, true, wanted, 7) && Answers(false, false, wanted, 7) && Answers(true, false, wanted, 7), "wanted %llu", (unsigned long long)wanted);
    // In the middle of a guest pass: only one that waits for what is being recorded.
    CHECK(!Answers(true, true, 6, 7), "on its way already: no submit brings it sooner");
    CHECK(!Answers(true, true, 0, 7) && !Answers(true, true, 1, ~0ull), "long done");
    CHECK(Answers(true, true, 7, 7), "being recorded: at once");
}

static void TestHeld()
{
    using Us = std::chrono::microseconds;
    const Us idle{ 4000 }, start{ 1'000'000 };
    // The GPU has work: only the bound, whenever it last had none.
    for (Us empty : { Us(0), start, Us(2'000'000) })
        CHECK(HeldUntil(start, empty, true, idle) == start + kBusyHold, "busy, %lld", (long long)empty.count());
    // It has none: from when it ran out, or from the recording's start if that came later.
    CHECK(HeldUntil(start, start - Us(5000), false, idle) == start + idle, "idle since before the recording");
    CHECK(HeldUntil(start, start + Us(7000), false, idle) == start + Us(11000), "idle since later");
    CHECK(HeldUntil(start, start, false, Us(0)) == start, "no hold");
    CHECK(kBusyHold > idle && kBusyHold < std::chrono::milliseconds(200), "bounded");
}

// The upload ring's slots as renderer.cpp hands them out (Begin, RingAllocate, SubmitRecorded), and a GPU that retires
// submissions in order. faults: a slot written while a submission that used it is in flight.
struct Ring
{
    static constexpr uint32_t kSlots = 12;
    static constexpr uint64_t kSlot = 16 << 20;
    bool whole = true, skips = true;  // skips: a submission passes over the slots the last one took, as the renderer does
    struct Submission { bool inFlight = false; std::vector<uint32_t> used; } subs[kSlots];
    std::deque<uint32_t> flight;
    uint32_t slot = 0, more = 0;
    uint64_t offset = 0, cuts = 0, took = 0, faults = 0;
    bool recording = false, open = false;

    void Retire()
    {
        subs[flight.front()].inFlight = false;
        flight.pop_front();
    }
    void Take(uint32_t t)
    {
        while (subs[t].inFlight)
            Retire();
        for (uint32_t f : flight)
            for (uint32_t u : subs[f].used)
                faults += u == t;
        if (t == slot)
            subs[slot].used.clear();
        subs[slot].used.push_back(t);
        offset = 0;
    }
    void Begin()
    {
        if (recording)
            return;
        Take(slot);
        recording = true;
    }
    void Submit()
    {
        if (!recording)
            return;
        cuts += open;
        subs[slot].inFlight = true;
        flight.push_back(slot);
        slot = (slot + 1 + (skips ? more : 0)) % kSlots;
        more = 0;
        recording = false;
    }
    void Allocate(uint64_t size)
    {
        Begin();
        const bool full = offset + size > kSlot;
        if (full && TakesNext(whole, open, false, more))
        {
            more++;
            took++;
            Take((slot + more) % kSlots);
        }
        else if (full || (more && !open))
        {
            Submit();
            Begin();
        }
        offset += size;
    }
};

static Ring Frames(bool whole, bool skips, uint32_t seed)
{
    Ring r;
    r.whole = whole;
    r.skips = skips;
    std::mt19937 rng(seed);
    for (int frame = 0; frame < 300; frame++)
    {
        const uint32_t passes = 5 + rng() % 20;
        for (uint32_t p = 0; p < passes; p++)
        {
            // Most passes are small; now and then one takes up to 45 MB, a few draws at a time or thousands.
            const uint64_t bytes = rng() % 6 ? rng() % (1 << 20) : rng() % (45u << 20);
            const uint32_t draw = 9184 + rng() % (rng() % 4 ? 20000 : 2000000);
            for (uint64_t at = 0; at < bytes; at += draw)
            {
                r.Allocate(draw);
                r.open = true;
                if (rng() % 4096 == 0 && !r.flight.empty())
                    r.Retire();
            }
            r.open = false;  // its resolve
            while (!r.flight.empty() && rng() % 3 == 0)
                r.Retire();
        }
        r.Submit();  // the present
    }
    return r;
}

static void TestSlots()
{
    CHECK(!TakesNext(false, true, false, 0), "passes may be cut: it submits");
    CHECK(!TakesNext(true, false, false, 0), "between two passes: it submits");
    CHECK(!TakesNext(true, true, true, 0), "a ring bound by the slot: what a draw reads can't lie in two");
    for (uint32_t more = 0; more < kMoreSlots; more++)
        CHECK(TakesNext(true, true, false, more), "in the middle of a pass, %u taken", more);
    CHECK(!TakesNext(true, true, false, kMoreSlots) && kMoreSlots < Ring::kSlots / 2, "not without end");
    uint64_t took = 0, cuts = 0, unskipped = 0;
    for (uint32_t seed = 1; seed <= 40; seed++)
    {
        const Ring whole = Frames(true, true, seed), cut = Frames(false, true, seed), wrong = Frames(true, false, seed);
        CHECK(whole.faults == 0 && whole.cuts == 0, "seed %u: %llu slots written while in use, %llu passes cut", seed, (unsigned long long)whole.faults, (unsigned long long)whole.cuts);
        CHECK(cut.faults == 0 && cut.took == 0, "seed %u, as before: %llu, %llu", seed, (unsigned long long)cut.faults, (unsigned long long)cut.took);
        took += whole.took;
        cuts += cut.cuts;
        unskipped += wrong.faults;
    }
    CHECK(took > 1000 && cuts > 1000, "the model meets full slots: %llu gone on in the next, %llu passes cut as before", (unsigned long long)took, (unsigned long long)cuts);
    CHECK(unskipped > 1000, "a next submission that doesn't pass over them is caught (%llu)", (unsigned long long)unskipped);
}

static std::string ReadFile(const char* path)
{
    std::ifstream f(path, std::ios::binary);
    std::ostringstream s;
    s << f.rdbuf();
    return s.str();
}
static size_t Count(const std::string& text, const std::string& what)
{
    size_t n = 0;
    for (size_t at = text.find(what); at != std::string::npos; at = text.find(what, at + what.size()))
        n++;
    return n;
}
// The text of the function whose first line contains `head` (to the first line that closes its indentation).
static std::string Function(const std::string& text, const std::string& head)
{
    const size_t at = text.find(head);
    if (at == std::string::npos)
        return {};
    const size_t line = text.rfind('\n', at) + 1;
    const std::string end = "\n" + text.substr(line, text.find_first_not_of(' ', line) - line) + "}\n";
    const size_t stop = text.find(end, at);
    return stop == std::string::npos ? std::string() : text.substr(at, stop - at);
}

static void TestRenderer(const std::string& s)
{
    CHECK(Count(s, "PassStaysWhole(") == 7, "the rule and its callers, %zu", Count(s, "PassStaysWhole("));
    const std::string starving = Function(s, "void SubmitIfStarving()\n        {"), idle = Function(s, "void SubmitIfIdle()\n    {"),
        due = Function(s, "void SubmitIfDue()\n    {"), until = Function(s, "RecordingDue()\n    {"), requested = Function(s, "void SubmitRequested()\n    {"), submit = Function(s, "void SubmitRecorded(int why"), begin = Function(s, "void BeginPass(RenderTarget*"),
        resolve = Function(s, "void Resolve()\n        {"), draw = Function(s, "void Draw(");
    CHECK(starving.find("PassStaysWhole(9)") < starving.find("SubmitRecorded(9)"), "an upload's submit asks first");
    CHECK(idle.find("PassStaysWhole(3)") < idle.find("SubmitRecorded(3)"), "the one after a ring batch");
    CHECK(due.find("if (PassStaysWhole(4))") < due.find("if (inFlight < depth ||") &&
        due.find("if (!PassStaysWhole(4, std::chrono::steady_clock::now() >= PassHeldUntil()))") < due.find("if (inFlight < depth ||"), "the idle loop's, but not for ever");
    CHECK(until.find("if (PassStaysWhole(4))\n            return PassHeldUntil();") != std::string::npos, "its park ends when the hold does");
    CHECK(s.find("if (!submit && !PassStaysWhole(8) &&") != std::string::npos, "the 128-draw check: never a guest's request");
    CHECK(Count(s, "g_submitRequested") == 1 && Count(s, "TakeSubmitRequest()") == 3 && draw.find("bool submit = TakeSubmitRequest();") != std::string::npos &&
        requested.find("if (TakeSubmitRequest() && s_vk)\n            SubmitRecorded(2);") != std::string::npos, "every request goes through the one question");
    const size_t cut = submit.find("s_guestPassCut = s_guestPassOpen;");
    CHECK(cut != std::string::npos && cut < submit.find("EndPass();"), "a submit notes whether it cuts");
    CHECK(begin.find("s_guestPassOpen = true;") != std::string::npos, "a pass opens the guest's");
    const size_t compare = begin.find("depth == s_passDepth && std::equal(color, color + 4, s_passColor))\n                {\n                    s_stats.cutPasses++;");
    CHECK(compare != std::string::npos && compare < begin.find("s_passColor[i] = color[i];"), "compared with the cut one's targets before they are replaced");
    CHECK(resolve.find("s_guestPassOpen = s_guestPassCut = false;") != std::string::npos &&
        resolve.find("s_guestPassOpen = s_guestPassCut = false;") < resolve.find("SubmitIfStarving()"), "a resolve ends it, before its own submit");
    CHECK(Count(s, "s_guestPassOpen = ") == 3 && Count(s, "s_passCut = ") == 2, "set nowhere else");
    const std::string ring = Function(s, "VkDeviceSize RingAllocate(VkDeviceSize size)\n        {");
    const size_t takes = ring.find("if (full && gpu::pass_cut::TakesNext(gpu::pass_cut::Whole(s_passCut, s_frame), s_guestPassOpen, s_ringBySlot, s_ringMore))"),
        more = ring.find("s_ringMore++;", takes), last = ring.find("const Submission& last = s_submissions[(s_slot + s_ringMore) % kSlots];", more),
        wait = ring.find("s_submitCv.wait(lock, [&] { return !last.inFlight; });", last),
        goes = ring.find("else if (full || (s_ringMore && !s_guestPassOpen))\n            {\n                SubmitRecorded(1);\n                Begin();", wait);
    CHECK(takes != std::string::npos && more != std::string::npos && last != std::string::npos && wait != std::string::npos && goes != std::string::npos,
        "a full slot: the next one in the middle of a pass, once its submission has retired, else a submit");
    CHECK(ring.find("return VkDeviceSize((s_slot + s_ringMore) % kSlots) * kSlotSize + offset;", goes) != std::string::npos && Count(s, "(s_slot) * kSlotSize") == 0,
        "one place turns a slot into an address");
    CHECK(submit.find("s_slot = (s_slot + 1 + s_ringMore) % kSlots;\n            s_ringMore = 0;") != std::string::npos && Count(s, "s_slot = ") == 2,
        "the next submission passes over the slots taken");
    const size_t win = s.find("const bool intelWindows = IntelIntegratedGpu();");
    CHECK(win != std::string::npos && s.rfind("#ifdef _WIN32", win) != std::string::npos && win - s.rfind("#ifdef _WIN32", win) < 40, "Windows only");
}

int main(int argc, char** argv)
{
    TestMode();
    TestWaits();
    TestAnswers();
    TestHeld();
    TestSlots();
    if (argc >= 2)
        TestRenderer(ReadFile(argv[1]));
    else
        printf("  (no source given: its checks skipped)\n");
    if (g_failures)
    {
        printf("pass_cut_test: %d FAILED\n", g_failures);
        return 1;
    }
    printf("pass_cut_test: all passed\n");
    return 0;
}

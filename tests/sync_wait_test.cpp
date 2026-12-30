// Tests for runtime/cpu/sync_wait.h (PR #93's blocking waits, the parts with logic of their own):
//   - EventCount: a wait returns at once when the count moved since the waiter last saw it, blocks until the next
//     Notify otherwise, ends at its deadline when nothing comes, and wakes for its predicate; two threads handing a
//     token back and forth 20,000 times through it lose no wake-up (a lost one would cost its whole timeout);
//   - VblankAddresses: an address counts once the vblank met a wait on it twice running, the endian bits don't
//     matter, another address between two sightings starts over, and it holds 8;
//   - ParkDeadline: the recording's due time when sooner than the backstop, else the backstop;
//   - BlockUntilDone (the write watch's stall while the command processor parks): one ask however long it waits,
//     woken by the completion's Notify (not a slice later), a completion without a Notify found when the slice runs
//     out (counted missed), the give-up bound, and no completion lost in 2,000 store/complete rounds;
//   - HandOverMet: the game's own tests on its big-endian flag (the worker waits while 0, the main thread while 1);
//   - kernel/imports_sync.cpp, read as text: the game's three waits for a file request wait here before their own code,
//     and its signal wakes them (without either, a race can freeze as it loads: about one in 2,500 did);
//   - gpu/command_processor.cpp, read as text: both kinds of the GPU's interrupts wake the waits on memory their handlers
//     write (the vblank's alone left a late picture's wait asleep until the next vblank: menus at 42.6 instead of 44.7
//     fps on an Intel laptop, single pictures 35 instead of 26 ms).
// From the repo root:
//   clang++ -std=c++20 -O2 -Iruntime tests/sync_wait_test.cpp -o build/sync_wait_test && build/sync_wait_test runtime/kernel/imports_sync.cpp runtime/gpu/command_processor.cpp
#include <cpu/sync_wait.h>

#include <atomic>
#include <chrono>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <thread>
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <timeapi.h>
#endif

using namespace syncwait;
using Clock = std::chrono::steady_clock;
using std::chrono::milliseconds;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } while (0)

static double Ms(Clock::duration d)
{
    return std::chrono::duration<double, std::milli>(d).count();
}

static void EventCountBasics()
{
    EventCount e;
    uint64_t seen = ~0ull;
    auto t0 = Clock::now();
    CHECK(e.WaitFor(seen, milliseconds(200)), "a count never seen: at once");
    CHECK(Ms(Clock::now() - t0) < 50, "at once took %.1f ms", Ms(Clock::now() - t0));
    CHECK(seen == e.Count(), "seen is the count after");

    t0 = Clock::now();
    CHECK(!e.WaitFor(seen, milliseconds(30)), "nothing came: times out");
    double took = Ms(Clock::now() - t0);
    CHECK(took >= 29 && took < 500, "the timeout took %.1f ms", took);
    CHECK(!e.Waiting(), "nobody counted in after the wait");

    e.Notify();
    t0 = Clock::now();
    CHECK(e.WaitFor(seen, milliseconds(200)), "a Notify before the wait: at once");
    CHECK(Ms(Clock::now() - t0) < 50, "took %.1f ms", Ms(Clock::now() - t0));

    // A Notify from another thread while blocked.
    std::thread t([&] { std::this_thread::sleep_for(milliseconds(20)); e.Notify(); });
    t0 = Clock::now();
    CHECK(e.WaitFor(seen, milliseconds(2000)), "woken by the other thread");
    took = Ms(Clock::now() - t0);
    CHECK(took >= 15 && took < 1000, "woken after %.1f ms", took);
    t.join();

    // The predicate: set by another thread, then a Notify (its owner's store, then the wake).
    std::atomic<bool> flag{ false };
    std::thread u([&] { std::this_thread::sleep_for(milliseconds(20)); flag = true; e.Notify(); });
    CHECK(e.WaitFor(seen, milliseconds(2000), [&] { return flag.load(); }), "the predicate's change wakes it");
    u.join();
    CHECK(e.WaitFor(seen, milliseconds(1), [] { return true; }) == true, "a predicate already met: true");

    // WaitUntil with a deadline in the past: no block.
    t0 = Clock::now();
    CHECK(!e.WaitUntil(seen, Clock::now() - milliseconds(5), [] { return false; }), "a past deadline: false");
    CHECK(Ms(Clock::now() - t0) < 50, "a past deadline took %.1f ms", Ms(Clock::now() - t0));
}

// Two threads pass a token back and forth, each blocking until it is theirs (the frame hand-over's shape). A lost
// wake-up costs the whole timeout (100 ms); 20,000 hand-overs must take far less than one such timeout each.
static void EventCountPingPong()
{
    EventCount e;
    std::atomic<int> turn{ 0 };
    std::atomic<int> timeouts{ 0 };
    constexpr int kRounds = 10000;
    auto side = [&](int me) {
        uint64_t seen = e.Count();
        for (int i = 0; i < kRounds; i++)
        {
            while (turn.load() != me)
                if (!e.WaitFor(seen, milliseconds(100), [&] { return turn.load() == me; }))
                    timeouts++;
            turn.store(1 - me);
            e.Notify();
        }
    };
    auto t0 = Clock::now();
    std::thread a(side, 0), b(side, 1);
    a.join();
    b.join();
    double took = Ms(Clock::now() - t0);
    CHECK(timeouts == 0, "%d wake-ups lost in %d hand-overs", timeouts.load(), 2 * kRounds);
    CHECK(took < 20000, "20,000 hand-overs took %.0f ms", took);
    printf("  ping-pong: %d hand-overs in %.0f ms, %d timeouts\n", 2 * kRounds, took, timeouts.load());
}

static void Vblank()
{
    VblankAddresses v;
    CHECK(!v.Contains(0x1A2B3C40), "empty");
    CHECK(!v.NoteMet(0x1A2B3C40), "once is not enough");
    CHECK(!v.Contains(0x1A2B3C40), "not after once");
    CHECK(v.NoteMet(0x1A2B3C42), "twice running (endian bits differ): now it is");
    CHECK(v.Contains(0x1A2B3C40) && v.Contains(0x1A2B3C41) && v.Contains(0x1A2B3C43), "any endian bits");
    CHECK(v.Contains(0xFA2B3C40), "the CPU's mapping bits above the physical address don't matter");
    CHECK(!v.Contains(0x1A2B3C44), "the next word is another address");
    CHECK(!v.NoteMet(0x1A2B3C40), "already in: not new");
    // Another address between two sightings starts over.
    CHECK(!v.NoteMet(0x00001000), "first sighting of B");
    CHECK(!v.NoteMet(0x00002000), "C between");
    CHECK(!v.NoteMet(0x00001000), "B again, but not running");
    CHECK(!v.Contains(0x00001000), "B not in");
    CHECK(v.NoteMet(0x00001000), "B twice running");
    // Eight slots.
    int added = 2;
    for (uint32_t a = 0x100000; added < VblankAddresses::kSlots + 2; a += 0x100)
    {
        v.NoteMet(a);
        bool now = v.NoteMet(a);
        if (added < VblankAddresses::kSlots)
            CHECK(now && v.Contains(a), "slot %d (%08X)", added, a);
        else
            CHECK(!now && !v.Contains(a), "full: %08X waits as before", a);
        added++;
    }
    CHECK(v.Contains(0x1A2B3C40) && v.Contains(0x00001000), "the first ones stay");
}

static void Deadline()
{
    const auto now = Clock::now();
    const auto backstop = milliseconds(20);
    CHECK(ParkDeadline(now, std::nullopt, backstop) == now + backstop, "no recording: the backstop");
    CHECK(ParkDeadline(now, now + milliseconds(2), backstop) == now + milliseconds(2), "due sooner: when due");
    CHECK(ParkDeadline(now, now + milliseconds(50), backstop) == now + backstop, "due later: the backstop");
    CHECK(ParkDeadline(now, now - milliseconds(1), backstop) == now - milliseconds(1), "already due: at once");
}

// The write watch's stall with the command processor parked (kCpSync). `completed` is the GPU's last completed
// submission (writewatch's s_completed); a "GPU" thread completes and notifies as SetCompleted does.
static void Stall()
{
    EventCount completions;
    std::atomic<uint64_t> completed{ 0 };
    int asks = 0;
    auto ask = [&] { asks++; };
    auto upTo = [&](uint64_t n) { return [&completed, n] { return completed.load() >= n; }; };
    const auto never = Clock::time_point::max();

    // Done by the time it starts (the caller looked just before): it has asked once, and doesn't block.
    completed = 1;
    StallResult r = BlockUntilDone(completions, upTo(1), ask, never, milliseconds(1));
    CHECK(r.done && r.blocks == 0 && r.missed == 0 && asks == 1, "done at the start: done %d, %u blocks, %u missed, %d asks", r.done,
        r.blocks, r.missed, asks);

    // The storm's case: the store's work is already submitted and completes 30 ms later. One ask, and the
    // completion's Notify ends the block (a 2 s slice: only the Notify can end it this soon).
    asks = 0;
    std::thread gpu([&] { std::this_thread::sleep_for(milliseconds(30)); completed = 2; completions.Notify(); });
    auto t0 = Clock::now();
    r = BlockUntilDone(completions, upTo(2), ask, never, milliseconds(2000));
    double took = Ms(Clock::now() - t0);
    gpu.join();
    CHECK(r.done && asks == 1, "done %d after %d asks, want 1", r.done, asks);
    CHECK(took >= 25 && took < 1000, "woken after %.1f ms (the completion at 30 ms)", took);
    CHECK(r.blocks >= 1 && r.missed == 0, "%u blocks, %u missed", r.blocks, r.missed);

    // With the write watch's 1 ms slices: about one block a ms (the backstop), still ONE ask. The old loop asked at
    // every 20 us poll: ~1,500 asks here, each a wake of the parked command processor.
    asks = 0;
    std::thread gpu2([&] { std::this_thread::sleep_for(milliseconds(30)); completed = 3; completions.Notify(); });
    t0 = Clock::now();
    r = BlockUntilDone(completions, upTo(3), ask, never, milliseconds(1));
    took = Ms(Clock::now() - t0);
    gpu2.join();
    CHECK(r.done && asks == 1, "1 ms slices: done %d after %d asks, want 1", r.done, asks);
    CHECK(r.blocks >= 1 && r.blocks <= 60 && r.missed == 0, "1 ms slices over %.1f ms: %u blocks, %u missed", took, r.blocks, r.missed);
    printf("  a 30 ms stall in 1 ms slices: 1 ask, %u blocks, %.1f ms\n", r.blocks, took);

    // A completion that comes without a Notify (none should): found when the slice runs out, and counted.
    asks = 0;
    std::thread gpu3([&] { std::this_thread::sleep_for(milliseconds(10)); completed = 4; });
    t0 = Clock::now();
    r = BlockUntilDone(completions, upTo(4), ask, never, milliseconds(40));
    took = Ms(Clock::now() - t0);
    gpu3.join();
    CHECK(r.done && asks == 1 && r.blocks == 1 && r.missed == 1, "no Notify: done %d, %d asks, %u blocks, %u missed (want 1, 1, 1)", r.done,
        asks, r.blocks, r.missed);
    CHECK(took >= 39 && took < 1000, "found after %.1f ms, want the slice's 40", took);

    // The give-up bound (the untile wait's): never done, it ends there, having asked once.
    asks = 0;
    t0 = Clock::now();
    r = BlockUntilDone(completions, [] { return false; }, ask, Clock::now() + milliseconds(30), milliseconds(1));
    took = Ms(Clock::now() - t0);
    CHECK(!r.done && asks == 1 && r.missed == 0, "the bound: done %d, %d asks, %u missed", r.done, asks, r.missed);
    CHECK(took >= 29 && took < 1000, "gave up after %.1f ms, want 30", took);

    // 2,000 rounds of a store waiting for the next submission and the GPU thread completing it (a short, varying
    // delay), with a 1 s slice: a lost completion would cost a whole slice and count as missed.
    constexpr uint64_t kRounds = 2000;
    std::atomic<uint64_t> wanted{ 4 };
    std::thread gpu4([&] {
        for (uint64_t n = 5; n < 5 + kRounds; n++)
        {
            while (wanted.load() < n)
                std::this_thread::yield();
            if (n % 3)
                std::this_thread::sleep_for(std::chrono::microseconds(n % 50));
            completed = n;
            completions.Notify();
        }
    });
    asks = 0;
    uint32_t missed = 0;
    t0 = Clock::now();
    for (uint64_t n = 5; n < 5 + kRounds; n++)
    {
        wanted = n;
        r = BlockUntilDone(completions, upTo(n), ask, never, milliseconds(1000));
        missed += r.missed;
        CHECK(r.done, "round %llu not done", (unsigned long long)n);
    }
    took = Ms(Clock::now() - t0);
    gpu4.join();
    CHECK(missed == 0 && asks == int(kRounds), "%u completions missed, %d asks in %llu rounds", missed, asks, (unsigned long long)kRounds);
    CHECK(took < 10000, "%llu rounds took %.0f ms", (unsigned long long)kRounds, took);
    printf("  stalls: %llu rounds in %.0f ms, %u missed\n", (unsigned long long)kRounds, took, missed);
}

static void HandOver()
{
    auto be = [](uint32_t v) { return __builtin_bswap32(v); };  // a big-endian guest word as a host load reads it
    CHECK(!HandOverMet(HandOverSide::Worker, be(0)), "worker: 0 waits");
    CHECK(HandOverMet(HandOverSide::Worker, be(1)), "worker: 1 goes");
    CHECK(HandOverMet(HandOverSide::Worker, be(2)), "worker: any other non-zero goes (bne)");
    CHECK(HandOverMet(HandOverSide::Worker, be(0x100)), "worker: 0x100 goes");
    CHECK(!HandOverMet(HandOverSide::Main, be(1)), "main: 1 waits");
    CHECK(HandOverMet(HandOverSide::Main, be(0)), "main: 0 goes");
    CHECK(HandOverMet(HandOverSide::Main, be(2)), "main: 2 goes too (the game's test is == 1)");
    CHECK(HandOverMet(HandOverSide::Main, 1u), "main: a host 1 is be32 0x01000000: not 1");
}

// The body of `SB_HOOK(name)` in `text`, or nothing.
static std::string Hook(const std::string& text, const std::string& name)
{
    const size_t at = text.find("SB_HOOK(" + name + ")"), end = at == std::string::npos ? at : text.find("\n}\n", at);
    return end == std::string::npos ? std::string() : text.substr(at, end - at);
}

static void FileRequests(const char* path)
{
    printf("file requests\n");
    std::ifstream f(path);
    const std::string text{ std::istreambuf_iterator<char>(f), {} };
    CHECK(!text.empty(), "can't read %s", path);
    for (const char* name : { "sub_8261D610", "sub_8261D6B0", "sub_8261D740" })
    {
        const std::string body = Hook(text, name);
        const size_t wait = body.find("WaitForRequest(base, ctx.r3.u32);"), own = body.find("SB_ORIGINAL(" + std::string(name) + ")(ctx, base);");
        CHECK(wait != std::string::npos && own != std::string::npos && wait < own, "%s doesn't wait for its request before its own code", name);
    }
    const std::string body = Hook(text, "sub_8262BE68");
    const size_t own = body.find("SB_ORIGINAL(sub_8262BE68)(ctx, base);"), notify = body.find("s_requestEnded.Notify();");
    CHECK(own != std::string::npos && notify != std::string::npos && own < notify, "the library's signal doesn't wake the waits");
    const size_t wait = text.find("void WaitForRequest(");
    CHECK(wait != std::string::npos && text.substr(wait, 400).find("BlockUntilDone(s_requestEnded, [&] { return LoadWord(base, request + 4) != 0; }") != std::string::npos,
        "WaitForRequest: until the status at +4 isn't 0");
}

// What is wrong with the command processor's text: "" if every interrupt's handler wakes the waits on what it writes.
static std::string InterruptsWrong(const std::string& s)
{
    auto count = [&](const char* what) { size_t n = 0; for (size_t at = 0; (at = s.find(what, at)) != std::string::npos; at++) n++; return n; };
    if (count("DispatchInterrupt(") != 3)
        return "an interrupt raised somewhere new, or not at all";
    const size_t picture = s.find("DispatchInterrupt(*guest, 1, n);"), vblank = s.find("DispatchInterrupt(thread.ppcContext, 0, 2);");
    if (picture == std::string::npos || s.substr(picture, 80).find("NoteInterruptRan();") == std::string::npos)
        return "the interrupt a finished picture raises";
    if (vblank == std::string::npos || s.substr(vblank, 600).find("NoteInterruptRan();") == std::string::npos)
        return "the vblank's interrupt";
    const size_t seen = s.find("uint64_t interruptRun = vblankSync ? s_interruptRuns.Count() : 0;"), look = s.find("LoadSwapped(poll) : s_regs[poll % REGISTER_COUNT];", seen);
    const size_t wait = s.find("s_interruptRuns.WaitFor(interruptRun, kVblankBlock);", look);
    return seen == std::string::npos || look == std::string::npos || wait == std::string::npos ? "the wait must take the count before it looks" : "";
}

static void Interrupts(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    CHECK(text.size() > 10000, "can't read %s", path);
    const std::string wrong = InterruptsWrong(text);
    CHECK(wrong.empty(), "%s: %s", path, wrong.c_str());
    // As it was: only the vblank's.
    std::string was = text;
    if (const size_t at = was.find("NoteInterruptRan();", was.find("DispatchInterrupt(*guest, 1, n);")); at != std::string::npos)
        was.erase(at, std::string("NoteInterruptRan();").size());
    CHECK(!InterruptsWrong(was).empty(), "a finished picture's interrupt that wakes nobody isn't noticed");
}

int main(int argc, char** argv)
{
#ifdef _WIN32
    // As the game does first thing (platform/win32/timer.cpp): 1 ms sleeps,
    // not the ~16 ms tick, which made the stand-in GPU thread's sleeps of
    // up to 49 us last ~11 ms each (2,000 rounds in 15-17 s).
    timeBeginPeriod(1);
#endif
    EventCountBasics();
    EventCountPingPong();
    Vblank();
    Deadline();
    Stall();
    HandOver();
    if (argc > 1)
        FileRequests(argv[1]);
    if (argc > 2)
        Interrupts(argv[2]);
#ifdef _WIN32
    timeEndPeriod(1);
#endif
    if (g_failures)
    {
        printf("%d FAILED\n", g_failures);
        return 1;
    }
    printf("all passed\n");
    return 0;
}

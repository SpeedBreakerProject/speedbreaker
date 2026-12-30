// Tests for gpu::still::Store (runtime/gpu/still_store.h), the copies kept of
// geometry that doesn't change, on a memory and a write watch of its own: a
// store to a page is noted only while the page is watched, as the real one's.
// Whatever the store calls kept must be what memory holds, and a copy must
// stay as it was until the GPU is done with the last submission that drew from
// it. renderer.cpp is read to check how it uses the store. From the repo root:
//   clang++ -std=c++20 -O2 -UNDEBUG -Iruntime tests/still_store_test.cpp -o build/still_store_test
//   build/still_store_test runtime/gpu/renderer.cpp
#include <gpu/still_store.h>

#include <cstdio>
#include <cstring>
#include <deque>
#include <fstream>
#include <map>
#include <random>
#include <set>
#include <sstream>
#include <string>

using namespace gpu::still;

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { if (g_failures++ < 20) { printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); printf(__VA_ARGS__); printf("\n"); } } } while (0)

namespace
{
    constexpr uint32_t kMemory = 48u << 20, kPage = 4096;
    std::vector<uint8_t> g_memory(kMemory);
    std::vector<uint64_t> g_written(kMemory / kPage);
    std::vector<bool> g_watched(kMemory / kPage);
    uint64_t g_sequence = 1, g_faults = 0, g_watchCalls = 0, g_watchedPages = 0;

    struct Fake
    {
        static uint64_t Current() { return g_sequence; }
        static void Watch(uint32_t base, uint32_t size)
        {
            g_watchCalls++;
            for (uint32_t p = base / kPage; p <= (base + size - 1) / kPage; p++)
            {
                g_watched[p] = true;
                g_watchedPages++;
            }
        }
        static bool WrittenSince(uint32_t base, uint32_t size, uint64_t sequence)
        {
            for (uint32_t p = base / kPage; p <= (base + size - 1) / kPage; p++)
                if (g_written[p] > sequence)
                    return true;
            return false;
        }
    };
    using S = Store<Fake>;

    void Clear()
    {
        std::fill(g_written.begin(), g_written.end(), 0);
        std::fill(g_watched.begin(), g_watched.end(), false);
        g_sequence = 1;
        g_faults = g_watchCalls = g_watchedPages = 0;
    }

    // A store of the guest's: noted only if the page is watched.
    void Poke(uint32_t at, uint8_t value)
    {
        const uint32_t p = at / kPage;
        if (g_watched[p])
        {
            g_written[p] = ++g_sequence;
            g_watched[p] = false;
            g_faults++;
        }
        g_memory[at] = value;
    }

    // What a draw does with a range: true if it could use a kept copy, or made one.
    bool Draw(S& s, std::vector<uint8_t>& room, uint32_t base, uint32_t size, uint32_t* place = nullptr)
    {
        const S::Found f = s.Ask(Vertices(base, size), base, size);
        if (!f.entry)
            return false;
        if (!f.kept)
        {
            const uint32_t at = s.Keep(f.entry, size);
            if (at == kNowhere)
                return false;
            memcpy(room.data() + at, g_memory.data() + base, size);
        }
        CHECK(memcmp(room.data() + f.entry->place, g_memory.data() + base, size) == 0, "a kept copy of %X+%u isn't what memory holds", base, size);
        if (place)
            *place = f.entry->place;
        return true;
    }
}

static void Keys()
{
    std::set<uint64_t> all;
    size_t n = 0;
    for (uint32_t base : { 0u, 4u, 0x1FFFFFFCu })
        for (uint32_t size : { 4u, 8u, kMaxVertexBytes })
            all.insert(Vertices(base, size)), n++;
    for (uint32_t base : { 0u, 2u, 0x1FFFFFFEu })
        for (uint32_t count : { 1u, 3u, kMaxIndices })
            for (bool is32 : { false, true })
                for (uint32_t endian = 0; endian < 4; endian++)
                    for (bool restart : { false, true })
                        all.insert(Indices(base, count, is32, endian, restart)), n++;
    CHECK(all.size() == n && !all.count(0), "%zu keys of %zu", all.size(), n);
    CHECK(On("1") && !On("0") && On(nullptr) == On("") && On("2") == On(nullptr) && On("10") == On(nullptr), "NFSMW_STILL");
}

// The way of a range that is drawn in every frame and never written.
static void Still()
{
    Clear();
    S s;
    std::vector<uint8_t> room(kBytes);
    for (uint32_t i = 0; i < kMemory; i += 997)
        g_memory[i] = uint8_t(i >> 7);
    uint32_t first = 0;
    for (uint32_t frame = 1; frame < 40; frame++)
    {
        for (int again = 0; again < 3; again++)  // several times a frame counts once
            if (Draw(s, room, 0x10000, 1000) && !first)
                first = frame;
        s.EndFrame(frame + 1, frame, frame ? frame - 1 : 0);
    }
    CHECK(first == S::kSeenFrames + 1 + S::kStillFrames, "kept from frame %u on", first);
    CHECK(g_watchCalls == 1 && s.GetCounts().copied == 1 && s.GetCounts().changed == 0, "%llu watches, %llu copies", (unsigned long long)g_watchCalls,
        (unsigned long long)s.GetCounts().copied);
    CHECK(s.GetCounts().keptBytes == s.GetCounts().kept * 1000 && s.GetCounts().kept > 90, "counted");
    // Written: the old way at once, and for a while.
    const uint32_t from = 40;
    Poke(0x10000 + 500, 99);
    uint32_t back = 0;
    for (uint32_t frame = from; frame < from + 200 && !back; frame++)
    {
        const bool kept = Draw(s, room, 0x10000, 1000);
        CHECK(frame != from || !kept, "a written range isn't kept");
        if (kept)
            back = frame;
        s.EndFrame(frame + 1, frame, frame - 1);
    }
    CHECK(back == from + S::kRestFrames + 1 + S::kStillFrames, "kept again %u frames later", back - from);
}

// Written in every frame, or by a neighbour on its page: few faults, never a wrong copy.
static void Restless()
{
    Clear();
    S s;
    std::vector<uint8_t> room(kBytes);
    uint32_t kept = 0;
    for (uint32_t frame = 1; frame <= 20000; frame++)
    {
        Poke(0x20000 + frame % 700, uint8_t(frame));
        kept += Draw(s, room, 0x20000, 700);
        s.EndFrame(frame + 1, frame, frame - 1);
    }
    CHECK(kept == 0 && s.GetCounts().copied == 0, "never kept, never copied: %u", kept);
    CHECK(g_faults >= 6 && g_faults <= 10, "%llu faults in 20,000 frames", (unsigned long long)g_faults);
    // One write every 3,000 frames: each time as if it were the first.
    Clear();
    S t;
    kept = 0;
    for (uint32_t frame = 1; frame <= 30000; frame++)
    {
        if (frame % 3000 == 0)
            Poke(0x30000, uint8_t(frame));
        kept += Draw(t, room, 0x30000, 64);
        t.EndFrame(frame + 1, frame, frame - 1);
    }
    CHECK(kept > 30000 - 11 * (S::kRestFrames + 10) && t.GetCounts().changed == 9 + 1, "kept in %u of 30,000 frames, %llu changes", kept,
        (unsigned long long)t.GetCounts().changed);
}

// Many ranges at once: watched in runs, so many a frame; a range that comes when the table's places are taken goes the old way.
static void Many()
{
    Clear();
    S s;
    std::vector<uint8_t> room(kBytes);
    // 600 neighbours of 256 bytes: one run.
    for (uint32_t frame = 1; frame <= S::kSeenFrames; frame++)
    {
        for (uint32_t i = 0; i < 600; i++)
            Draw(s, room, 0x100000 + (i * 7 % 600) * 256, 256);
        s.EndFrame(frame + 1, frame, frame - 1);
    }
    CHECK(g_watchCalls == 1 && g_watchedPages == (600 * 256 + kPage - 1) / kPage && s.GetCounts().watched == 600, "%llu runs, %llu pages, %llu ranges",
        (unsigned long long)g_watchCalls, (unsigned long long)g_watchedPages, (unsigned long long)s.GetCounts().watched);
    // 200 apart from each other: kRunsAFrame of them a frame.
    Clear();
    S t;
    uint32_t frame = 1;
    uint64_t before = 0;
    for (; frame <= 20; frame++)
    {
        for (uint32_t i = 0; i < 200; i++)
            Draw(t, room, 0x200000 + i * 3 * kPage, 300);
        t.EndFrame(frame + 1, frame, frame - 1);
        CHECK(g_watchCalls - before <= S::kRunsAFrame, "%llu runs in a frame", (unsigned long long)(g_watchCalls - before));
        before = g_watchCalls;
    }
    CHECK(g_watchCalls == 200 && t.GetCounts().copied == 200, "%llu runs, %llu copies", (unsigned long long)g_watchCalls, (unsigned long long)t.GetCounts().copied);
    // More than the queue holds, and more than the table: nothing is lost, only later or not at all.
    Clear();
    S u;
    std::set<uint32_t> kept;
    for (frame = 1; frame <= 200; frame++)
    {
        for (uint32_t i = 0; i < 20000; i++)
            if (Draw(u, room, i * 64, 64))
                kept.insert(i);
        u.EndFrame(frame + 1, frame, frame - 1);
    }
    CHECK(kept.size() > 14000 && kept.size() <= S::kEntries && u.GetCounts().crowded > 0, "%zu of 20,000 kept", kept.size());
}

// The room: given up segment by segment, and never written while the GPU may still read it.
static void Room()
{
    Clear();
    S s;
    std::vector<uint8_t> room(kBytes);
    // Ranges of 64 KB: 64 fill a segment. The GPU finishes nothing.
    auto fill = [&](uint32_t frames, uint32_t from, uint64_t completed, uint32_t first, uint32_t count) {
        uint32_t copies = 0;
        for (uint32_t f = 0; f < frames; f++)
        {
            for (uint32_t i = first; i < first + count; i++)
                Draw(s, room, i * kMaxVertexBytes, kMaxVertexBytes);
            s.EndFrame(from + f + 1, 1000 + from + f, completed);
        }
        copies = uint32_t(s.GetCounts().copied);
        return copies;
    };
    uint32_t copies = fill(60, 1, 0, 0, 600);
    CHECK(copies == kSegments * 64 && s.GetCounts().full > 0 && s.GetCounts().givenUp == 1, "%u copies with no segment coming free, %llu given up", copies,
        (unsigned long long)s.GetCounts().givenUp);
    // It finishes the submission before the one that was recorded when the first segment was given up: no change yet.
    copies = fill(3, 61, 1000 + 1 + S::kSeenFrames, 0, 600);
    CHECK(copies == kSegments * 64 && s.GetCounts().givenUp == 1, "%u copies while a submission that may read the segment runs", copies);
    // It finishes everything up to then: the segment is free and filled again, and the one after it is given up.
    copies = fill(1, 64, 1060, 0, 600);
    copies = fill(1, 65, 1060, 0, 600);
    CHECK(s.GetCounts().givenUp == 2 && copies == (kSegments + 1) * 64, "%u copies, %llu given up", copies, (unsigned long long)s.GetCounts().givenUp);
    S::Entry e;
    CHECK(s.Keep(&e, kSegmentBytes + 1) == kNowhere && e.state == S::State::kFree, "more than a segment never fits");
}

// All of it together against a model: shifting scenes, stores everywhere, a GPU some submissions behind.
static void Everything(uint32_t seed)
{
    Clear();
    std::mt19937 rng(seed);
    auto pick = [&](uint32_t n) { return uint32_t(rng() % n); };
    S s;
    std::vector<uint8_t> room(kBytes);
    struct Range { uint32_t base, size, writes; };
    struct Use { uint32_t place; std::vector<uint8_t> want; };
    struct Submission { uint64_t number; std::vector<Use> uses; };
    std::vector<Range> scene;
    std::deque<Submission> flight;
    uint64_t submission = 1, completed = 0, drawn = 0, kept = 0, checked = 0;
    flight.push_back({ submission, {} });
    auto range = [&] {
        const uint32_t size = pick(3) ? (pick(500) + 1) * 4 : (pick(16000) + 1) * 4;
        return Range{ pick((kMemory - size) / 4) * 4, size, pick(20) ? 0u : pick(3) + 1 };
    };
    for (int i = 0; i < 100; i++)
        scene.push_back(range());
    for (uint32_t frame = 1; frame <= 2500; frame++)
    {
        // The scene moves on: a few ranges a frame, now and then most of it.
        for (uint32_t i = frame % 400 == 0 ? 80 : pick(6); i; i--)
            scene[pick(uint32_t(scene.size()))] = range();
        for (const Range& r : scene)
        {
            if (r.writes == 1 || (r.writes == 2 && frame % 3 == 0) || (r.writes == 3 && pick(150) == 0))
                Poke(r.base + pick(r.size), uint8_t(rng()));
            if (pick(6) == 0)
                continue;
            uint32_t place = 0;
            drawn++;
            if (Draw(s, room, r.base, r.size, &place))
            {
                kept++;
                if (pick(8) == 0)
                    flight.back().uses.push_back({ place, { g_memory.begin() + r.base, g_memory.begin() + r.base + r.size } });
            }
            if (pick(60) == 0)  // stores into pages that hold other ranges too
                Poke(pick(kMemory), uint8_t(rng()));
            if (pick(100) == 0)
                flight.push_back({ ++submission, {} });
        }
        while (flight.size() > 1 && (flight.size() > 12 || pick(3)))
        {
            // The GPU reads now, long after the draws were recorded.
            for (const Use& u : flight.front().uses)
            {
                checked++;
                CHECK(memcmp(room.data() + u.place, u.want.data(), u.want.size()) == 0, "seed %u, frame %u: a copy changed before the GPU read it", seed, frame);
            }
            completed = flight.front().number;
            flight.pop_front();
        }
        s.EndFrame(frame + 1, submission, completed);
    }
    const Counts& n = s.GetCounts();
    CHECK(kept > drawn / 2 && checked > 5000 && n.givenUp >= 4 && n.changed > 100, "seed %u: %llu of %llu kept, %llu checked, %llu segments given up, %llu changed",
        seed, (unsigned long long)kept, (unsigned long long)drawn, (unsigned long long)checked, (unsigned long long)n.givenUp, (unsigned long long)n.changed);
}

// What is wrong with a renderer's text: "" if it uses the store as it must.
static std::string Wrong(const std::string& s)
{
    auto count = [&](const char* what) { size_t n = 0; for (size_t at = 0; (at = s.find(what, at)) != std::string::npos; at++) n++; return n; };
    if (count("s_stillVertices = !s_ringBySlot && props.limits.maxStorageBufferRange >= kRingSize + gpu::still::kBytes;") != 1 || count("s_stillVertices = ") != 2)
        return "vertices are read behind the slots only where the shaders see that far";
    if (count("s_ringBound = kRingSize + gpu::still::kBytes;") != 1 || count("Bound(s_ringBySlot, offset, kSlotSize, s_ringBound)") != 1)
        return "what the descriptors bind";
    if (count("bci.size = kRingSize + (s_stillIndices ? gpu::still::kBytes : 0);") != 1 || count("memplan::kRingBytes + (s_stillIndices ? gpu::still::kBytes : 0)") != 1)
        return "the buffer's size";
    if (count("s_ringHost + kRingSize + place") != 3 || count("return kRingSize + f.entry->place;") != 2 || count("return kRingSize + place;") != 1)
        return "a copy's place is counted from the slots' end";
    // Guest memory the GPU wrote and the CPU's copy lacks is never copied from; that is asked before each copy.
    if (count("if (!f.entry || !CpuHolds(base, size))") != 1 || count("if (!f.kept && (!f.entry || !CpuHolds(base, bytes)))") != 1)
        return "copied without asking whether the CPU's memory holds it";
    if (count("return !writewatch::GpuWritePending(base, size) && !writewatch::AnyGpuOwned(base, size);") != 1)
        return "CpuHolds";
    // On hosts with 16 KB pages a neighbour's stores cost a fault each, every frame, unless they count.
    if (count("return writewatch::HostPagesWrittenSince(base, size, sequence);") != 1)
        return "a range in a page the game keeps writing isn't left alone";
    // A list with a reset index is kept only as the pipelines restart: at 0xFFFF.
    if (count("count <= gpu::still::kMaxIndices && (!restart || (!src.is32 && resetIndex == 0xFFFF))") != 1)
        return "which index lists are kept";
    // The four places a draw has are shared: copies from the start, kept ranges from the end.
    if (count("pc.vfRedirect[3 - stillCount++]") != 1 || count("copyCount + stillCount < 4") != 2 || count("copyCount < 4") != 0)
        return "more than four ranges";
    const size_t swap = s.find("    void OnSwap(uint64_t frame)"), end = s.find("StillOnSwap(frame);", swap);
    if (swap == std::string::npos || end == std::string::npos || count("s_still->EndFrame(uint32_t(frame), s_submissionCounter, completed);") != 1)
        return "the frame's end";
    const size_t choice = s.find("s_stillVertices = !s_ringBySlot"), slot = s.find("s_ringBySlot = gpu::ring::BySlot("), ring = s.find("        CreateRing();");
    if (slot > choice || choice > ring || ring == std::string::npos)
        return "the choice comes after the slots' and before the ring is made";
    return "";
}

static void Renderer(const char* path)
{
    std::ifstream in(path, std::ios::binary);
    std::stringstream ss;
    ss << in.rdbuf();
    const std::string text = ss.str(), wrong = Wrong(text);
    CHECK(text.size() > 100000, "%s can't be read", path);
    CHECK(wrong.empty(), "%s: %s", path, wrong.c_str());
    auto altered = [&](const char* from, const char* to) {
        std::string t = text;
        const size_t at = t.find(from);
        CHECK(at != std::string::npos, "not there to alter: %s", from);
        if (at != std::string::npos)
            t.replace(at, std::string(from).size(), to);
        return !Wrong(t).empty();
    };
    CHECK(altered("s_stillVertices = !s_ringBySlot && ", "s_stillVertices = "), "vertices behind a slot's descriptor");
    CHECK(altered("if (!f.entry || !CpuHolds(base, size))", "if (!f.entry)"), "a copy of what only the GPU has");
    CHECK(altered("(!restart || (!src.is32 && resetIndex == 0xFFFF))", "true"), "any reset index");
    CHECK(altered("copyCount + stillCount < 4", "copyCount < 4"), "a fifth range");
    CHECK(altered("writewatch::HostPagesWrittenSince(base", "writewatch::WrittenSince(base"), "a fault a frame for a neighbour");
}

int main(int argc, char** argv)
{
    Keys();
    Still();
    Restless();
    Many();
    Room();
    for (uint32_t seed = 1; seed <= 4; seed++)
        Everything(seed);
    if (argc > 1)
        Renderer(argv[1]);
    printf("%s\n", g_failures ? "still_store_test: FAILED" : "still_store_test: ok");
    return g_failures != 0;
}

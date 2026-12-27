// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// ea_mixer_test <ppc dir>: a render callback waits for the game's own mixer
// when it would find nothing to play (apu/ea_mixer.h).
//   1. The rule: the voice is empty only while the mixer runs and neither
//      buffer has been handed over; the queue a wait leaves the output is at
//      least one of the device's pulls.
//   2. The mixer (two buffers), XAudio's callbacks (audio_cadence.h), the
//      output's queue and a device, as a model in 0.05 ms steps, with the
//      rule and without it:
//      - a mixer that keeps up: not one wait, and every callback where it was;
//      - a late block of 12-20 ms: silences without the rule, none with it;
//      - a longer one (up to 80 ms): never more silences than without, and the
//        wait never empties the device's queue;
//      - many late blocks in a row (sounds starting, as a race begins);
//      - a mixer that stops for good: the callbacks carry on at real time.
//   3. The generated code still matches what the header names (a different
//      XEX or recompiler config must fail here, not silently in a game).
// Build by hand: c++ -std=c++20 -O2 -I runtime tests/ea_mixer_test.cpp -o /tmp/ea_mixer_test
#include <apu/audio_cadence.h>
#include <apu/ea_mixer.h>

#include <cmath>
#include <cstdio>
#include <deque>
#include <filesystem>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace
{
    int s_failed = 0;

    void Check(bool ok, const std::string& what)
    {
        if (!ok)
        {
            s_failed++;
            fprintf(stderr, "FAIL: %s\n", what.c_str());
        }
    }

    using namespace apu::ea_mixer;

    void Rule()
    {
        for (uint32_t a = 0; a <= 2; a++)
            for (uint32_t b = 0; b <= 2; b++)
            {
                Check(VoiceIsEmpty(true, a, b) == (a != Submitted && b != Submitted), "empty: neither buffer submitted");
                Check(!VoiceIsEmpty(false, a, b), "a mixer that isn't mixing is never waited for");
            }
        Check(Wait(true, 8, 8, 0) && Wait(true, 5, 8, 0), "waits while the queue can spare the time");
        Check(!Wait(true, 4, 8, 0) && !Wait(true, 0, 8, 0), "never below half the queue's target");
        Check(!Wait(false, 10, 8, 0), "nothing to wait for: no wait");
        Check(!Wait(true, 10, 8, kMostNs), "a wait ends");
        // audio.cpp's target: two device buffers, at least 4 frames.
        for (int samples = 64; samples <= 8192; samples += 16)
        {
            const int target = std::max(4, (2 * samples + 255) / 256);
            Check(QueueFloor(target) * 256 >= samples, "the floor is at least one pull (" + std::to_string(samples) + " samples)");
            Check(QueueFloor(target) < target, "and under the target");
        }
    }

    constexpr double kStep = 0.05, kFrame = 256000.0 / 48000.0;  // ms

    struct Result
    {
        int callbacks = 0, silent = 0, waits = 0, deviceDry = 0, minQueued = 1 << 30;
        double worstWait = 0;
        std::vector<double> times;  // each callback's
    };

    // `seconds` of play. A block takes blockMs(its number, now) to mix; the
    // device takes `pull` samples at a time.
    Result Play(bool rule, double seconds, int pull, const std::function<double(int, double)>& blockMs)
    {
        Result r;
        const int target = std::max(4, (2 * pull + 255) / 256);
        apu::AudioCadence cadence;
        uint32_t state[2] = { Free, Free };
        std::deque<int> submitted;     // the voice's queue
        int write = 0, block = 0;
        bool woken = false;
        double mixUntil = -1;          // the block under way is done then
        int queued = 0;                // samples in the output's queue
        double devicePull = 40.0;      // the device's next pull
        double nextTick = 0;
        int owedCallbacks = 0;         // of this tick
        double waitFrom = -1;
        for (double t = 0; t < seconds * 1000; t += kStep)
        {
            // The device.
            if (t >= devicePull)
            {
                devicePull += pull / 48.0;
                if (queued < pull)
                    r.deviceDry++;
                queued = std::max(0, queued - pull);
                if (t > 200)
                    r.minQueued = std::min(r.minQueued, queued);
            }
            // The game's mixer: a block done is handed over, the next begun
            // while there is a free buffer.
            if (mixUntil >= 0 && t >= mixUntil)
            {
                state[write] = Submitted;
                submitted.push_back(write);
                write ^= 1;
                mixUntil = -1;
                woken = true;
            }
            if (mixUntil < 0 && woken)
            {
                if (state[write] == Free)
                    mixUntil = t + blockMs(block++, t);
                else
                    woken = false;
            }
            // The audio thread.
            if (owedCallbacks == 0 && t >= nextTick)
            {
                nextTick += kFrame;
                owedCallbacks = cadence.Frames(queued / 256, target);
            }
            if (owedCallbacks > 0)
            {
                const bool empty = VoiceIsEmpty(true, state[0], state[1]);
                if (empty && waitFrom < 0)
                {
                    waitFrom = t;
                    r.waits++;
                }
                if (rule && empty && Wait(true, queued / 256, target, int64_t((t - waitFrom) * 1e6)))
                    continue;
                if (waitFrom >= 0)
                    r.worstWait = std::max(r.worstWait, t - waitFrom);
                waitFrom = -1;
                // XAudio's pass: a buffer played and freed, or silence.
                if (!submitted.empty())
                {
                    state[submitted.front()] = Free;
                    submitted.pop_front();
                }
                else if (t > 100)
                    r.silent++;
                woken = true;
                queued += 256;
                r.callbacks++;
                r.times.push_back(t);
                owedCallbacks--;
            }
        }
        return r;
    }

    std::string Say(const Result& a, const Result& b)
    {
        char s[200];
        snprintf(s, sizeof(s), " (without: %d silent, least queued %d; with: %d silent, %d late callbacks, longest wait %.1f ms, least queued %d)",
            a.silent, a.minQueued, b.silent, b.waits, b.worstWait, b.minQueued);
        return s;
    }

    void Model()
    {
        // The device's pulls: a Mac's (512 samples), a Pixel's (960), 1024.
        for (int pull : { 512, 960, 1024 })
        {
            const std::string at = std::to_string(pull) + "-sample pulls: ";
            auto both = [&](double seconds, const std::function<double(int, double)>& ms) {
                return std::pair(Play(false, seconds, pull, ms), Play(true, seconds, pull, ms));
            };
            {
                const auto [a, b] = both(60, [](int, double) { return 1.2; });
                Check(a.silent == 0 && b.silent == 0 && a.deviceDry == b.deviceDry, at + "a mixer that keeps up plays without a gap" + Say(a, b));
                Check(b.worstWait <= 1.3 && a.times.size() == b.times.size(), at + "and is as good as never waited for" + Say(a, b));
                int moved = 0;
                for (size_t i = 200; i < std::min(a.times.size(), b.times.size()); i++)
                    moved += a.times[i] != b.times[i];
                Check(moved == 0, at + "every callback is where it was (" + std::to_string(moved) + " moved)");
            }
            // One late block every 2 s.
            int without = 0;
            for (double late = 12; late <= 80; late += 2)
            {
                const auto [a, b] = both(60, [late](int n, double) { return n % 375 == 374 ? late : 1.2; });
                without += a.silent;
                const std::string what = at + "a block of " + std::to_string(int(late)) + " ms now and then";
                Check(b.silent <= a.silent, what + ": never more silence than without" + Say(a, b));
                Check(b.deviceDry <= a.deviceDry, what + ": the wait never empties the device's queue" + Say(a, b));
                if (pull >= 960 && late <= 20)
                    Check(b.silent == 0, what + ": no silence" + Say(a, b));
            }
            Check(without > 100, at + "the model crackles without the rule (" + std::to_string(without) + ")");
            // A race's start as measured: about every tenth block takes 8-18 ms.
            {
                const auto [a, b] = both(20, [](int n, double) { return n % 10 == 7 ? 8.0 + (n * 7 % 11) : 1.2; });
                Check(a.silent > 20 && b.silent * 10 <= a.silent && b.deviceDry <= a.deviceDry, at + "many sounds starting" + Say(a, b));
            }
            // A mixer that stops for good after 5 s: the callbacks go on.
            {
                const auto [a, b] = both(30, [](int, double t) { return t < 5000 ? 1.2 : 1e9; });
                const double all = 30000 / kFrame;
                Check(std::fabs(b.callbacks - all) < all * 0.01, at + "a mixer that stops: the callbacks carry on at real time ("
                    + std::to_string(b.callbacks) + " of " + std::to_string(int(all)) + ")");
                Check(b.deviceDry <= a.deviceDry, at + "a mixer that stops: the device still gets its audio" + Say(a, b));
            }
        }
    }

    // The generated functions: name -> body (the PPC_FUNC_IMPL block).
    std::map<std::string, std::string> LoadFunctions(const std::filesystem::path& ppc, const std::vector<std::string>& names)
    {
        std::map<std::string, std::string> found;
        for (const auto& entry : std::filesystem::directory_iterator(ppc))
        {
            const std::string file = entry.path().filename().string();
            if (file.rfind("ppc_recomp.", 0) != 0 || entry.path().extension() != ".cpp")
                continue;
            std::ifstream in(entry.path(), std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            const std::string text = ss.str();
            for (const std::string& name : names)
            {
                const size_t at = text.find("PPC_FUNC_IMPL(__imp__" + name + ") {");
                if (at == std::string::npos)
                    continue;
                const size_t end = text.find("\n}\n", at);
                found[name] = text.substr(at, end == std::string::npos ? std::string::npos : end - at);
            }
        }
        return found;
    }

    // `body` holds these lines in this order (each a substring of a line,
    // later ones after earlier ones; other lines may come between).
    bool InOrder(const std::string& body, const std::vector<std::string>& lines)
    {
        size_t at = 0;
        for (const std::string& l : lines)
        {
            at = body.find(l, at);
            if (at == std::string::npos)
                return false;
            at += l.size();
        }
        return true;
    }

    void GeneratedCode(const std::filesystem::path& ppc)
    {
        const std::string thread = "sub_825E3C30", pass = "sub_825E4140", packet = "sub_825E4160";
        static_assert(kThread == 0x825E3C30);
        auto f = LoadFunctions(ppc, { thread, pass, packet });
        for (const std::string& n : { thread, pass, packet })
            Check(f.count(n) == 1, "ppc/ has " + n);
        if (f.size() != 3)
            return;
        // The states' offset: a word each at mixer + (3158 + n) * 4.
        static_assert(kBuffers == 3158 * 4 && kMixing == 146);
        const std::string& t = f[thread];
        // It waits for its event (+12452), then mixes while the buffer it
        // writes next (+12448 which) is free and it mixes (+146): 6,144 bytes
        // (256 samples of 6 channels), marked mixed, handed to the voice
        // (+152) and marked so.
        Check(InOrder(t, { "// li r23,1", "// li r28,2", "// lwz r3,12452(r31)", "// bl 0x82852ff8", "// lwz r11,12448(r31)",
                  "// addi r8,r11,3158", "// lwzx r6,r7,r31", "// cmpwi cr6,r6,0", "// lbz r3,146(r31)" }),
            "sub_825E3C30 wakes by its event and looks at the state of the buffer it fills next, then at +146");
        Check(InOrder(t, { "// bl 0x825d05d0", "// li r5,6144", "// lwz r11,12448(r31)", "// addi r9,r11,3158", "// stwx r23,r8,r31",
                  "// lwz r3,152(r31)", "// bl 0x82851d10", "// lwz r11,12444(r31)", "// addi r10,r11,3158", "// stwx r28,r9,r31" }),
            "sub_825E3C30 marks a buffer mixed (1), hands it to the voice, then marks it submitted (2)");
        Check(InOrder(t, { "// stwx r28,r9,r31", "// lwz r11,12448(r31)", "// addi r8,r11,3158", "// lwzx r6,r7,r31", "// cmpwi cr6,r6,0",
                  "// beq cr6,0x825e3d14" }),
            "sub_825E3C30 mixes the next block at once while a buffer is free");
        // XAudio's callbacks: a pass wakes the thread; a buffer played is
        // marked free, then the thread woken.
        Check(InOrder(f[pass], { "// lwz r10,0(r3)", "// lwz r3,12452(r10)", "// b 0x82852fc8" }), "sub_825E4140 wakes the mixer");
        Check(InOrder(f[packet], { "// lwz r9,4(r3)", "// li r10,0", "// stw r10,0(r9)", "// lwz r3,12452(r11)", "// b 0x82852fc8" }),
            "sub_825E4160 frees the buffer, then wakes the mixer");
    }
}

int main(int argc, char** argv)
{
    Rule();
    Model();
    if (argc > 1)
        GeneratedCode(argv[1]);
    else
    {
        fprintf(stderr, "FAIL: usage: ea_mixer_test <ppc dir>\n");
        s_failed++;
    }
    if (s_failed)
    {
        fprintf(stderr, "%d check(s) failed\n", s_failed);
        return 1;
    }
    printf("ea_mixer_test: all checks passed\n");
    return 0;
}

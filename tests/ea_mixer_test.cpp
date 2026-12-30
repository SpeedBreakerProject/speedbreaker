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
//   3. The hand-over of a buffer: every order in which the steps of the
//      mixer's loop and of XAudio's pass can fall, walked through. As the game
//      does it, some end with a mixer that waits for good; with Handover none
//      does, and none has it fill a buffer that is still to be played.
//   4. The generated code still matches what the header names (a different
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

    // The hand-over. Two threads, a step at a time, each step one access to
    // what they share: the mixer's loop (sub_825E3C30 and its wait) and
    // XAudio's pass over the voice with its two callbacks.
    enum class Way
    {
        Game,        // the callback frees the buffer, whatever its mark says
        Ours,        // Handover
        FreesTwice,  // (faulty on purpose) notes it and frees it as well
        NeverTakes,  // (faulty on purpose) notes it, and nobody frees it
    };

    struct HandoverWorld
    {
        enum Mixer : uint8_t { TakeBefore, Sleep, TakeAfter, Look, Mix, HandOver, Submit, Mark, Next };
        enum Pass : uint8_t { Start, Play, Read, SetFree, Wake, Note, Release };

        uint32_t state[2] = { Free, Free };
        uint8_t mix = 0, hand = 0;             // which it fills next, which it hands over next
        uint8_t queue[2] = {}, queued = 0;     // the voice's packets, the oldest first
        uint8_t held = 0;                      // a packet played whose place isn't free yet
        uint8_t playing = 0;
        bool event = false, seesMixed = false;
        Mixer mixer = TakeBefore;
        Pass pass = Start;
        Handover handover;
        // What a step did.
        bool mixed = false, overwrote = false;

        HandoverWorld() = default;
        HandoverWorld(const HandoverWorld& o) { *this = o; }
        HandoverWorld& operator=(const HandoverWorld& o)
        {
            for (int i = 0; i < 2; i++)
            {
                state[i] = o.state[i];
                queue[i] = o.queue[i];
            }
            mix = o.mix, hand = o.hand, queued = o.queued, held = o.held, playing = o.playing;
            event = o.event, seesMixed = o.seesMixed, mixer = o.mixer, pass = o.pass;
            handover.Reset();
            for (uint32_t i = 0; i < 2; i++)
                if (o.handover.Noted(i))
                    handover.Played(i, Mixed);
            mixed = overwrote = false;
            return *this;
        }

        uint32_t Key() const
        {
            uint32_t k = state[0] | state[1] << 2 | mix << 4 | hand << 5 | queue[0] << 6 | queue[1] << 7 | queued << 8 | held << 10 |
                playing << 11 | event << 12 | seesMixed << 13 | mixer << 14 | pass << 18;
            return k | uint32_t(handover.Noted(0)) << 21 | uint32_t(handover.Noted(1)) << 22;
        }

        bool Take(Way way)
        {
            bool any = false;
            for (uint32_t i = 0; i < 2 && way != Way::Game && way != Way::NeverTakes; i++)
                if (handover.Take(i))
                {
                    state[i] = Free;
                    any = true;
                }
            return any;
        }

        // The mixer's next step; false: it sleeps.
        bool StepMixer(Way way)
        {
            switch (mixer)
            {
            case TakeBefore: mixer = Take(way) ? Look : Sleep; break;
            case Sleep:
                if (!event)
                    return false;
                event = false;
                mixer = TakeAfter;
                break;
            case TakeAfter: Take(way); mixer = Look; break;
            case Look: mixer = state[mix] == Free ? Mix : TakeBefore; break;
            case Mix:
                mixed = true;
                for (int i = 0; i < queued; i++)
                    overwrote |= queue[i] == mix;
                overwrote |= pass != Start && pass != Play && playing == mix && !held && pass != Release && state[mix] != Free;
                state[mix] = Mixed;
                mixer = HandOver;
                break;
            // (The voice takes two packets; one just played may still have its place.)
            case HandOver: mixer = state[hand] == Mixed && queued + held < 2 ? Submit : Next; break;
            case Submit: queue[queued++] = hand; mixer = Mark; break;
            case Mark: state[hand] = Submitted; hand ^= 1; mixer = HandOver; break;
            case Next: mix ^= 1; mixer = Look; break;
            }
            return true;
        }

        // XAudio's, which never sleeps: a pass every 5.33 ms.
        void StepPass(Way way, bool holdsPlace)
        {
            switch (pass)
            {
            case Start: event = true; pass = Play; break;  // sub_825E4140
            case Play:
                if (!queued)
                {
                    pass = Start;
                    break;
                }
                playing = queue[0];
                queue[0] = queue[1], queue[1] = 0;
                queued--;
                held = holdsPlace;
                pass = way == Way::Game ? SetFree : Read;
                break;
            case Read:  // sub_825E4160, from here
                seesMixed = state[playing] == Mixed;
                pass = seesMixed ? Note : SetFree;
                break;
            case Note:
                handover.Played(playing, Mixed);
                pass = way == Way::FreesTwice ? SetFree : Release;
                break;
            case SetFree: state[playing] = Free; pass = Wake; break;
            case Wake: event = true; pass = Release; break;
            case Release: held = 0, playing = 0, seesMixed = false; pass = Start; break;
            }
        }
    };

    struct Walk
    {
        size_t states = 0, dead = 0, overwrites = 0;
    };

    // Every state the two can reach; `dead`: those from which the mixer never
    // fills another buffer, whoever runs when.
    Walk WalkHandover(Way way, bool holdsPlace)
    {
        std::map<uint32_t, size_t> number;
        std::vector<HandoverWorld> worlds;
        std::vector<std::vector<size_t>> from;  // the states that lead to each
        std::vector<char> mixes;                // the next step may fill a buffer
        Walk walk;
        auto add = [&](const HandoverWorld& w) {
            const auto [at, fresh] = number.emplace(w.Key(), worlds.size());
            if (fresh)
            {
                worlds.push_back(w);
                from.emplace_back();
                mixes.push_back(0);
            }
            return at->second;
        };
        add(HandoverWorld());
        for (size_t i = 0; i < worlds.size(); i++)
            for (int thread = 0; thread < 2; thread++)
            {
                HandoverWorld w = worlds[i];
                if (thread == 0 && !w.StepMixer(way))
                    continue;
                if (thread == 1)
                    w.StepPass(way, holdsPlace);
                mixes[i] |= w.mixed;
                walk.overwrites += w.overwrote;
                const size_t to = add(w);
                from[to].push_back(i);
            }
        std::vector<char> lives(worlds.size(), 0);
        std::vector<size_t> open;
        for (size_t i = 0; i < worlds.size(); i++)
            if (mixes[i])
            {
                lives[i] = 1;
                open.push_back(i);
            }
        while (!open.empty())
        {
            const size_t i = open.back();
            open.pop_back();
            for (size_t f : from[i])
                if (!lives[f])
                {
                    lives[f] = 1;
                    open.push_back(f);
                }
        }
        walk.states = worlds.size();
        for (char l : lives)
            walk.dead += !l;
        return walk;
    }

    void HandoverOrders()
    {
        for (bool holdsPlace : { false, true })
        {
            const std::string at = holdsPlace ? "a packet's place is free after its callback: " : "a packet's place is free before its callback: ";
            auto say = [](const Walk& w) {
                return " (" + std::to_string(w.states) + " states, " + std::to_string(w.dead) + " dead, " + std::to_string(w.overwrites) + " overwrites)";
            };
            const Walk game = WalkHandover(Way::Game, holdsPlace), ours = WalkHandover(Way::Ours, holdsPlace);
            Check(game.dead > 0 && game.overwrites == 0, at + "the model shows the game's own fault" + say(game));
            Check(ours.dead == 0, at + "the mixer never waits for good" + say(ours));
            Check(ours.overwrites == 0, at + "nor fills a buffer still to be played" + say(ours));
            Check(ours.states > 100, at + "the walk goes somewhere" + say(ours));
            const Walk twice = WalkHandover(Way::FreesTwice, holdsPlace), never = WalkHandover(Way::NeverTakes, holdsPlace);
            Check(twice.dead + twice.overwrites > 0, at + "a buffer freed twice shows" + say(twice));
            Check(never.dead > 0, at + "one that nobody frees shows" + say(never));
            printf("hand-over, %sthe game's%s, ours%s\n", at.c_str(), say(game).c_str(), say(ours).c_str());
        }
        // The class by itself.
        Handover h;
        Check(h.Played(0, Submitted) && h.Played(1, Free) && !h.Noted(0) && !h.Noted(1), "a marked buffer is freed by the callback");
        Check(!h.Played(1, Mixed) && h.Noted(1) && !h.Noted(0) && !h.Take(0) && h.Take(1) && !h.Take(1) && !h.Noted(1),
            "one that isn't is noted, and freed once");
        h.Played(0, Mixed);
        h.Reset();
        Check(!h.Noted(0) && !h.Take(0), "a mixer that starts has none noted");
    }

    // The generated functions: name -> body (the PPC_FUNC_IMPL block).
    // `calls`: how often the code calls the mixer's wait.
    const std::string kWait = "// bl 0x82852ff8";
    std::map<std::string, std::string> LoadFunctions(const std::filesystem::path& ppc, const std::vector<std::string>& names, size_t& calls)
    {
        std::map<std::string, std::string> found;
        calls = 0;
        for (const auto& entry : std::filesystem::directory_iterator(ppc))
        {
            const std::string file = entry.path().filename().string();
            if (file.rfind("ppc_recomp.", 0) != 0 || entry.path().extension() != ".cpp")
                continue;
            std::ifstream in(entry.path(), std::ios::binary);
            std::stringstream ss;
            ss << in.rdbuf();
            const std::string text = ss.str();
            for (size_t at = text.find(kWait); at != std::string::npos; at = text.find(kWait, at + 1))
                calls++;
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
        size_t waits = 0;
        auto f = LoadFunctions(ppc, { thread, pass, packet }, waits);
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
        // Which buffer is next: two words before the event.
        static_assert(kNextToMix == 12448 && kNextToHand == 12444);
        Check(InOrder(t, { "// lwz r3,12452(r31)", "// bl 0x82852ff8", "// lwz r11,12448(r31)" }), "sub_825E3C30 doesn't look at what its wait returns");
        Check(waits == 1, "sub_82852FF8 is the mixer's wait and nobody else's (" + std::to_string(waits) + " calls)");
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
    HandoverOrders();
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

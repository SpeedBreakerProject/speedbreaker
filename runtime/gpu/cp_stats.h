// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Android only (included under __ANDROID__ by command_processor.cpp and
// renderer.cpp, and by tests/cp_stats_test.cpp): NFSMW_CP_STATS, where the
// command processor's frame goes on the phone. A diagnostic: nothing it does
// changes what is drawn. With NFSMW_CP_STATS=1 (or 2), a [cpstats] line every
// 120 frames, beside [perf]:
//   - the command processor thread's frame: its busy time ([perf]'s "CP
//     busy": wall time in ring batches outside the timed waits), the waits by
//     kind, the rest (the idle loop: the ring empty, and the submits made
//     between batches), its CPU time (the thread's clock), the time it was
//     runnable but not running (schedstat's run delay), and its CPU cycles and
//     instructions (a perf counter on the thread itself, where the kernel
//     allows one: "n/a" otherwise). "busy Mcycles" = busy time x the thread's
//     cycles per CPU nanosecond: the cycles its work took, a figure the CPU's
//     clock doesn't move (the main figure for command-processor changes);
//   - =2 also reads the thread's clock and cycles at every batch's start and
//     end and around the submits between batches (four system calls a batch,
//     a cost of its own: for checking the estimate, not for measuring);
//   - what the draws recorded a frame: Vulkan state commands by kind, the
//     texture sets pushed (and their descriptors), push constants, index
//     buffer binds, draw calls, vertex snapshot copies;
//   - every thread's CPU and run delay a frame (schedstat), the busiest first.
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>
#if defined(__linux__)
#include <dirent.h>
#include <linux/perf_event.h>
#include <sys/syscall.h>
#include <unistd.h>
#endif

namespace gpu::cpstats
{
    // NFSMW_CP_STATS: 0 (off, the default), 1, 2 (also per batch).
    inline int Level()
    {
        static const int level = [] {
            const char* v = std::getenv("NFSMW_CP_STATS");
            return v ? std::clamp(std::atoi(v), 0, 2) : 0;
        }();
        return level;
    }

    // What the draws recorded (written by the command processor's thread
    // only; read there too, at its [cpstats] line).
    struct Counts
    {
        uint64_t batches = 0, pipelines = 0, viewports = 0, scissors = 0, stencils = 0, blends = 0, biases = 0, sets = 0,
            pushSets = 0, pushWrites = 0, pushConstants = 0, indexBinds = 0, drawCalls = 0, copies = 0, copyBytes = 0,
            conversions = 0, convertedIndices = 0;
    };
    inline Counts g_counts;

    inline uint64_t ThreadCpuNs()
    {
#if defined(__linux__) || defined(__APPLE__)
        timespec t{};
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &t);
        return uint64_t(t.tv_sec) * 1000000000ull + uint64_t(t.tv_nsec);
#else
        return 0;
#endif
    }

    // A thread's /proc schedstat: time on a CPU, time runnable but waiting
    // for one (run delay), and its timeslices.
    struct Sched
    {
        uint64_t run = 0, delay = 0, slices = 0;
    };

    // "<run ns> <delay ns> <slices>" (the file's one line).
    inline bool ParseSched(const char* text, Sched& s)
    {
        unsigned long long a = 0, b = 0, c = 0;
        if (!text || sscanf(text, "%llu %llu %llu", &a, &b, &c) != 3)
            return false;
        s = { a, b, c };
        return true;
    }

    struct ThreadTimes
    {
        int tid = 0;
        std::string name;
        Sched sched;
    };

#if defined(__linux__)
    inline bool ReadFileLine(const char* path, char* out, size_t size)
    {
        FILE* f = fopen(path, "r");
        if (!f)
            return false;
        const bool ok = fgets(out, int(size), f) != nullptr;
        fclose(f);
        return ok;
    }

    // Every thread of this process: its name and schedstat.
    inline std::vector<ThreadTimes> ReadThreads()
    {
        std::vector<ThreadTimes> threads;
        DIR* dir = opendir("/proc/self/task");
        if (!dir)
            return threads;
        while (dirent* e = readdir(dir))
        {
            if (e->d_name[0] < '0' || e->d_name[0] > '9')
                continue;
            ThreadTimes t;
            t.tid = atoi(e->d_name);
            char path[64], line[128];
            snprintf(path, sizeof(path), "/proc/self/task/%s/schedstat", e->d_name);
            if (!ReadFileLine(path, line, sizeof(line)) || !ParseSched(line, t.sched))
                continue;
            snprintf(path, sizeof(path), "/proc/self/task/%s/comm", e->d_name);
            if (ReadFileLine(path, line, sizeof(line)))
            {
                line[strcspn(line, "\n")] = 0;
                t.name = line;
            }
            threads.push_back(std::move(t));
        }
        closedir(dir);
        return threads;
    }

    // A hardware counter on the calling thread (any CPU it runs on), user and
    // kernel time; -1 where the kernel refuses it.
    inline int OpenCounter(uint64_t config)
    {
        perf_event_attr a{};
        a.type = PERF_TYPE_HARDWARE;
        a.size = sizeof(a);
        a.config = config;
        a.exclude_hv = 1;
        return int(syscall(__NR_perf_event_open, &a, 0, -1, -1, 0));
    }

    inline uint64_t ReadCounter(int fd)
    {
        uint64_t v = 0;
        if (fd < 0 || read(fd, &v, sizeof(v)) != ssize_t(sizeof(v)))
            return 0;
        return v;
    }

    // The thread's tid.
    inline int ThreadId() { return int(syscall(SYS_gettid)); }
#endif

    // The command processor's own clocks: its thread's CPU time, cycles and
    // instructions, opened on that thread (OpenOnThisThread) and read there.
    struct CpClocks
    {
        int cycles = -1, instructions = -1, tid = 0;
        bool opened = false;
        void OpenOnThisThread()
        {
#if defined(__linux__)
            if (opened)
                return;
            opened = true;
            tid = ThreadId();
            cycles = OpenCounter(PERF_COUNT_HW_CPU_CYCLES);
            instructions = OpenCounter(PERF_COUNT_HW_INSTRUCTIONS);
            fprintf(stderr, "[cpstats] NFSMW_CP_STATS=%d: command processor tid %d, cycle counter %s, instruction counter %s\n", Level(), tid,
                cycles >= 0 ? "on" : "refused", instructions >= 0 ? "on" : "refused");
#endif
        }
        struct Reading
        {
            uint64_t cpuNs = 0, cycles = 0, instructions = 0;
        };
        Reading Now() const
        {
            Reading r;
            r.cpuNs = ThreadCpuNs();
#if defined(__linux__)
            r.cycles = ReadCounter(cycles);
            r.instructions = ReadCounter(instructions);
#endif
            return r;
        }
    };
    inline CpClocks g_clocks;

    // Level 2: the clocks inside batches and inside the submits between them.
    struct Split
    {
        uint64_t batchCpuNs = 0, batchCycles = 0, submitCpuNs = 0, submitCycles = 0;
    };
    inline Split g_split;
    // Level 2 only: a reading at a split's start (zero otherwise), and its end
    // added to `cpu` and `cycles`.
    inline CpClocks::Reading SplitStart()
    {
        return Level() >= 2 ? g_clocks.Now() : CpClocks::Reading{};
    }
    inline void SplitEnd(const CpClocks::Reading& start, uint64_t& cpu, uint64_t& cycles)
    {
        if (Level() < 2)
            return;
        const CpClocks::Reading end = g_clocks.Now();
        cpu += end.cpuNs - start.cpuNs;
        cycles += end.cycles - start.cycles;
    }

    // The per-frame text of every thread's CPU and run delay since `last`
    // (matched by tid), the busiest `top` first; `cpTid`'s own figures out.
    inline std::string ThreadsText(const std::vector<ThreadTimes>& now, const std::vector<ThreadTimes>& last, double frames, size_t top,
        Sched* cpOut, int cpTid, Sched* mainOut)
    {
        struct Row
        {
            const ThreadTimes* t;
            Sched d;
        };
        std::vector<Row> rows;
        for (const ThreadTimes& t : now)
        {
            Sched d = t.sched;
            for (const ThreadTimes& l : last)
                if (l.tid == t.tid)
                {
                    d = { t.sched.run - l.sched.run, t.sched.delay - l.sched.delay, t.sched.slices - l.sched.slices };
                    break;
                }
            if (t.tid == cpTid && cpOut)
                *cpOut = d;
            if (t.name == "nfsmw-main" && mainOut)
                *mainOut = d;
            rows.push_back({ &t, d });
        }
        std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.d.run > b.d.run; });
        std::string text;
        uint64_t total = 0;
        for (const Row& r : rows)
            total += r.d.run;
        char buf[160];
        snprintf(buf, sizeof(buf), "all %.2f ms", double(total) / 1e6 / frames);
        text = buf;
        for (size_t i = 0; i < rows.size() && i < top; i++)
        {
            snprintf(buf, sizeof(buf), ", %s %.2f (%.2f)", rows[i].t->name.c_str(), double(rows[i].d.run) / 1e6 / frames,
                double(rows[i].d.delay) / 1e6 / frames);
            text += buf;
        }
        return text;
    }
}

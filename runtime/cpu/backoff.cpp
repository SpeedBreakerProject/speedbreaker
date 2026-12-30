// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See backoff.h.
#include <stdafx.h>
#include "backoff.h"
#include "host_cpu.h"
#include "efficiency.h"

#include <atomic>
#include <bit>
#include <condition_variable>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <thread>

#if defined(__APPLE__)
#include <pthread.h>
#include <pthread/qos.h>
#include <time.h>
#endif

namespace backoff
{
    namespace
    {
        using Clock = std::chrono::steady_clock;

        const char* const kNames[kKinds] = { "sleep0", "yield", "gpu wait" };
        const char* const kSwitches[kKinds] = { "NFSMW_SLEEP0_BACKOFF", nullptr, "NFSMW_GPU_WAIT_BACKOFF" };

        // A sleep this much later than asked is a stretched one (coalesced).
        constexpr auto kLate = std::chrono::milliseconds(2);
        // After one, the thread yields for this long.
        constexpr auto kYieldAfterLate = std::chrono::seconds(1);

        struct Counters
        {
            std::atomic<uint64_t> calls{ 0 }, sleeps{ 0 }, sleptNs{ 0 }, maxNs{ 0 }, late{ 0 }, yieldedAfterLate{ 0 };
        };
        Counters s_counters[kKinds];

        bool LogEnabled()
        {
            static const bool log = [] { const char* v = std::getenv("NFSMW_BACKOFF_LOG"); return v && v[0] == '1'; }();
            return log;
        }

        // A [backoff] line every 10 s, from whichever thread notices first.
        void MaybeLog(Clock::time_point now)
        {
            static std::atomic<int64_t> s_next{ 0 };
            static const Clock::time_point s_start = now;
            int64_t t = std::chrono::duration_cast<std::chrono::milliseconds>(now - s_start).count();
            int64_t next = s_next.load(std::memory_order_relaxed);
            if (next == 0)
            {
                s_next.compare_exchange_strong(next, t + 10000);
                return;
            }
            if (t < next || !s_next.compare_exchange_strong(next, t + 10000))
                return;
            char line[640];
            int n = snprintf(line, sizeof(line), "[backoff] %.0f s:", t / 1000.0);
            for (int k = 0; k < kKinds && n < int(sizeof(line)); k++)
            {
                Counters& c = s_counters[k];
                uint64_t calls = c.calls.exchange(0), sleeps = c.sleeps.exchange(0), ns = c.sleptNs.exchange(0);
                uint64_t maxNs = c.maxNs.exchange(0), late = c.late.exchange(0), yielded = c.yieldedAfterLate.exchange(0);
                n += snprintf(line + n, sizeof(line) - n, "%s %s %llu/s, slept %llu/s (avg %.0f us, max %.0f us), late %llu, yielded after late %llu",
                    k ? ";" : "", kNames[k], (unsigned long long)(calls / 10), (unsigned long long)(sleeps / 10),
                    sleeps ? ns / 1000.0 / sleeps : 0.0, maxNs / 1000.0, (unsigned long long)late, (unsigned long long)yielded);
            }
            fprintf(stderr, "%s\n", line);
        }

        // Once per thread that sleeps (with the log): its name and, on Apple,
        // its QoS class, which decides how much macOS may stretch its timers.
        void NoteThread()
        {
            thread_local bool noted = false;
            if (noted)
                return;
            noted = true;
#if defined(__APPLE__)
            char name[64] = {};
            pthread_getname_np(pthread_self(), name, sizeof(name));
            qos_class_t qos = QOS_CLASS_UNSPECIFIED;
            int relative = 0;
            pthread_get_qos_class_np(pthread_self(), &qos, &relative);
            fprintf(stderr, "[backoff] thread %s sleeps (QoS class 0x%x)\n", name[0] ? name : "?", unsigned(qos));
#endif
        }
    }

    bool SwitchedOff(Kind kind)
    {
        static const bool off[kKinds] = {
            [] { const char* v = std::getenv(kSwitches[kSleep0]); return v && v[0] == '0'; }(),
            false,  // NtYieldExecution has no switch
            [] { const char* v = std::getenv(kSwitches[kGpuWait]); return v && v[0] == '0'; }(),
        };
        return off[kind];
    }

    bool Enabled(Kind kind)
    {
#if defined(__linux__) || defined(__APPLE__)
        return kind != kYield && !SwitchedOff(kind);  // (NtYieldExecution: counted only)
#else
        (void)kind;
        return false;
#endif
    }

    void Sleep(Kind kind, std::chrono::microseconds time)
    {
        thread_local Clock::time_point yieldUntil{};
        const bool log = LogEnabled();
        auto start = Clock::now();
        if (start < yieldUntil)
        {
            if (log)
                s_counters[kind].yieldedAfterLate.fetch_add(1, std::memory_order_relaxed);
            std::this_thread::yield();
            return;
        }
#if defined(__APPLE__)
        auto ns = std::chrono::duration_cast<std::chrono::nanoseconds>(time).count();
        timespec request{ time_t(ns / 1000000000), long(ns % 1000000000) };
        nanosleep(&request, nullptr);
#else
        hostcpu::TightenTimerSlack();
        std::this_thread::sleep_for(time);
#endif
        auto end = Clock::now();
        bool late = end - start > time + kLate;
        // The last 8 sleeps' lateness. With efficiency's kLateGuard (item #71)
        // it takes 2 late sleeps of the last 8 to start the second of yields:
        // a stretched timer (App Nap's ~10 ms) makes every sleep late, so that
        // still starts it on the second one, while a thread preempted once
        // (an iPhone at nominal: one sleep in about 50 thousand ends 2-7 ms
        // late) no longer spins a core for a whole second each time.
        thread_local uint8_t lateBits = 0;
        lateBits = uint8_t((lateBits << 1) | (late ? 1 : 0));
        if (late && (!efficiency::On(efficiency::kLateGuard) || std::popcount(lateBits) >= 2))
            yieldUntil = end + kYieldAfterLate;
#if defined(__ANDROID__)
        // Android: a late sleep starts no second of yields (v0.1.9 had none).
        // The guard is for macOS's stretched timers; on Android a late sleep
        // is a preempted one (Pixel 7 Pro: 7-9 of 12-19 thousand 100 us sleeps
        // every 10 s ended 2-6 ms late), and each made the thread yield for
        // the next second: the frame hand-over's player (the guest main
        // thread, in the menus) and D3D's GPU waits (in races) polled with
        // back-to-back yields, the main thread took 77-97% of an X1 core and
        // held the X1 cluster at ~2.1 GHz in the menus.
        // NFSMW_LATE_YIELD=1 brings the second of yields back (to measure).
        static const bool lateYield = [] { const char* v = std::getenv("NFSMW_LATE_YIELD"); return v && v[0] == '1'; }();
        if (!lateYield)
            yieldUntil = {};
#endif
        if (log)
        {
            NoteThread();
            Counters& c = s_counters[kind];
            uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(end - start).count());
            c.sleeps.fetch_add(1, std::memory_order_relaxed);
            c.sleptNs.fetch_add(ns, std::memory_order_relaxed);
            uint64_t max = c.maxNs.load(std::memory_order_relaxed);
            while (ns > max && !c.maxNs.compare_exchange_weak(max, ns, std::memory_order_relaxed))
            {
            }
            if (late)
                c.late.fetch_add(1, std::memory_order_relaxed);
        }
    }

    void ZeroDelay(Kind kind)
    {
        if (LogEnabled())
        {
            s_counters[kind].calls.fetch_add(1, std::memory_order_relaxed);
            MaybeLog(Clock::now());
        }
        if (Enabled(kind))
        {
            thread_local Clock::time_point firstZero[kKinds]{}, lastZero[kKinds]{};
            auto now = Clock::now();
            if (now - lastZero[kind] > std::chrono::microseconds(300))
                firstZero[kind] = now;
            lastZero[kind] = now;
            // 1 ms of yields, 0.25 ms with efficiency's kSleep0 (item #71).
            const auto window = kind == kSleep0 && efficiency::On(efficiency::kSleep0) ? std::chrono::microseconds(250)
                                                                                         : std::chrono::microseconds(1000);
            if (now - firstZero[kind] > window)
            {
                Sleep(kind, std::chrono::microseconds(100));
                lastZero[kind] = Clock::now();
                return;
            }
        }
        std::this_thread::yield();
    }

    void CountGpuWaitPoll()
    {
        if (LogEnabled())
        {
            s_counters[kGpuWait].calls.fetch_add(1, std::memory_order_relaxed);
            MaybeLog(Clock::now());
        }
    }

    void CountYield()
    {
        if (LogEnabled())
        {
            s_counters[kYield].calls.fetch_add(1, std::memory_order_relaxed);
            MaybeLog(Clock::now());
        }
    }

    namespace
    {
        // NoteGpuProgress's count, and the GPU waits waiting for it to move.
        // A waiter counts itself in before it looks under the mutex, and a
        // notifier adds before it looks for waiters (both sequentially
        // consistent), so a step is never missed: either the waiter sees the
        // new count, or the notifier sees the waiter and notifies under the
        // mutex, which the waiter only releases inside its wait.
        std::atomic<uint64_t> s_gpuProgress{ 0 };
        std::atomic<int> s_gpuWaiters{ 0 };
        std::mutex s_gpuMutex;
        std::condition_variable s_gpuCv;
    }

    void NoteGpuProgress()
    {
        s_gpuProgress.fetch_add(1);
        if (s_gpuWaiters.load() > 0)
        {
            std::lock_guard lock(s_gpuMutex);
            s_gpuCv.notify_all();
        }
    }

    void GpuWaitPoll(std::chrono::microseconds time)
    {
        if (!efficiency::On(efficiency::kGpuWait))
        {
            Sleep(kGpuWait, time);
            return;
        }
        // The count at this thread's last poll: progress since then means
        // what the game polls may have changed: let it look first.
        thread_local uint64_t seen = ~0ull;
        uint64_t now = s_gpuProgress.load(std::memory_order_acquire);
        if (now == seen)
        {
            const auto start = Clock::now();
            s_gpuWaiters.fetch_add(1);
            {
                std::unique_lock lock(s_gpuMutex);
                s_gpuCv.wait_for(lock, std::chrono::milliseconds(1), [&] { return s_gpuProgress.load(std::memory_order_acquire) != seen; });
            }
            s_gpuWaiters.fetch_sub(1);
            now = s_gpuProgress.load(std::memory_order_acquire);
            if (LogEnabled())
            {
                NoteThread();
                Counters& c = s_counters[kGpuWait];
                uint64_t ns = uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(Clock::now() - start).count());
                c.sleeps.fetch_add(1, std::memory_order_relaxed);
                c.sleptNs.fetch_add(ns, std::memory_order_relaxed);
                uint64_t max = c.maxNs.load(std::memory_order_relaxed);
                while (ns > max && !c.maxNs.compare_exchange_weak(max, ns, std::memory_order_relaxed))
                {
                }
            }
        }
        seen = now;
    }
}

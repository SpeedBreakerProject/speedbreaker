// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once
#include <array>
#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <optional>

namespace gpu::motionprofile
{
    inline const bool kEnabled = [] {
        const char* value = std::getenv("NFSMW_MOTION_BLUR_PROFILE");
        if (!value || !value[0] || std::strcmp(value, "0") == 0)
            return false;
        if (std::strcmp(value, "1") == 0)
            return true;
        std::fprintf(stderr, "[motion-profile] invalid NFSMW_MOTION_BLUR_PROFILE='%s'; use 0 or 1\n", value);
        return false;
    }();

    enum class Phase { Capture, Vectors, CombinedDraw, Count };
    struct CpuCounter { std::atomic<uint64_t> ns{ 0 }, calls{ 0 }; };
    inline std::array<CpuCounter, size_t(Phase::Count)> g_cpu;
    struct CpuTotals { uint64_t ns = 0, calls = 0; };

    class CpuTimer
    {
        CpuCounter* counter = nullptr;
        std::chrono::steady_clock::time_point start;
    public:
        explicit CpuTimer(Phase phase, bool wanted = true)
        {
            if (kEnabled && wanted)
            {
                counter = &g_cpu[size_t(phase)];
                start = std::chrono::steady_clock::now();
            }
        }
        CpuTimer(const CpuTimer&) = delete;
        CpuTimer& operator=(const CpuTimer&) = delete;
        ~CpuTimer()
        {
            if (counter)
            {
                const auto elapsed = std::chrono::steady_clock::now() - start;
                counter->ns.fetch_add(uint64_t(std::chrono::duration_cast<std::chrono::nanoseconds>(elapsed).count()), std::memory_order_relaxed);
                counter->calls.fetch_add(1, std::memory_order_relaxed);
            }
        }
    };

    inline CpuTotals ReadCpu(Phase phase)
    {
        const auto& counter = g_cpu[size_t(phase)];
        return { counter.ns.load(std::memory_order_relaxed), counter.calls.load(std::memory_order_relaxed) };
    }

    inline uint64_t TimestampNs(uint64_t begin, uint64_t end, uint32_t validBits, double period)
    {
        assert(validBits > 0 && validBits <= 64 && period > 0);
        const uint64_t mask = validBits == 64 ? ~0ull : (1ull << validBits) - 1;
        return uint64_t(double((end - begin) & mask) * period);
    }

    inline uint64_t UncoveredTimestampNs(uint64_t begin, uint64_t end, uint64_t previousEnd, bool havePrevious,
        uint32_t validBits, double period)
    {
        // Modular ordering requires intervals/gaps shorter than half the timestamp range.
        assert(validBits > 0 && validBits <= 64 && period > 0);
        const uint64_t mask = validBits == 64 ? ~0ull : (1ull << validBits) - 1;
        uint64_t ticks = (end - begin) & mask;
        const uint64_t overlap = (previousEnd - begin) & mask;
        if (havePrevious && overlap < (1ull << (validBits - 1)))
            ticks = overlap < ticks ? ticks - overlap : 0;
        return uint64_t(double(ticks) * period);
    }

    struct GpuSample
    {
        uint64_t frame = 0, rendererNs = 0, blurNs = 0;
        uint32_t modeMask = 0, draws = 0, vectorDraws = 0, movingDraws = 0, markerDraws = 0;
        uint32_t blurDraws = 0, blurTimedDraws = 0, queryOverflow = 0, queryFailures = 0;
        bool timed = false, frameEnd = false;
    };
    struct GpuTotals
    {
        uint64_t firstFrame = 0, lastFrame = 0, frames = 0, submissions = 0, timedSubmissions = 0;
        uint64_t rendererNs = 0, blurNs = 0, draws = 0, vectorDraws = 0, movingDraws = 0, markerDraws = 0;
        uint64_t blurDraws = 0, blurTimedDraws = 0, queryOverflow = 0, queryFailures = 0;
        uint32_t modeMask = 0;
    };

    // Completion-thread only. A present closes the frame after all its
    // renderer submissions have retired; CPU-side logging never reads this.
    class GpuWindow
    {
        GpuTotals totals;
    public:
        std::optional<GpuTotals> Add(const GpuSample& sample)
        {
            assert(sample.frame > 0 && (!totals.lastFrame || sample.frame >= totals.lastFrame));
            if (!totals.firstFrame)
                totals.firstFrame = sample.frame;
            totals.lastFrame = sample.frame;
            totals.modeMask |= sample.modeMask;
            totals.submissions++;
            totals.timedSubmissions += sample.timed;
            totals.rendererNs += sample.rendererNs;
            totals.blurNs += sample.blurNs;
            totals.draws += sample.draws;
            totals.vectorDraws += sample.vectorDraws;
            totals.movingDraws += sample.movingDraws;
            totals.markerDraws += sample.markerDraws;
            totals.blurDraws += sample.blurDraws;
            totals.blurTimedDraws += sample.blurTimedDraws;
            totals.queryOverflow += sample.queryOverflow;
            totals.queryFailures += sample.queryFailures;
            if (sample.frameEnd)
            {
                totals.frames++;
                if (sample.frame % 120 == 0)
                {
                    const GpuTotals result = totals;
                    totals = {};
                    return result;
                }
            }
            return std::nullopt;
        }
    };
}

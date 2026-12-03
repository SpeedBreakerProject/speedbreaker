// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// The parts of PR #93's blocking waits (cpu/efficiency.h's sync changes;
// Simonxdd) that have logic of their own, header only so that
// tests/sync_wait_test.cpp checks them alone:
//   - EventCount: what D3D's fence waits, WAIT_REG_MEM's vblank waits and the
//     frame hand-over block on (debug/d3d_waits.cpp, gpu/command_processor.cpp,
//     kernel/imports_sync.cpp);
//   - VblankAddresses: which memory a WAIT_REG_MEM waits on is written by the
//     vblank interrupt (command_processor.cpp's vblank thread finds them);
//   - ParkDeadline: how long the idle command processor parks;
//   - BlockUntilDone: the write watch's stall for the GPU while the command
//     processor parks (kernel/write_watch.cpp);
//   - HandOverMet: the frame hand-over's two tests on the game's flag.
#pragma once
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>

namespace syncwait
{
    // A count of events, and the threads blocked for the next one. A waiter
    // keeps the count it last saw (`seen`): when the count moved since, a
    // wait returns at once (the waiter looks again at what it waits for);
    // otherwise it blocks until Notify, or until `pred` holds when woken, at
    // most until its deadline. A waiter counts itself in before it looks
    // under the mutex, and Notify adds to the count before it looks for
    // waiters (both sequentially consistent), so no event is lost: either the
    // waiter sees the new count, or Notify sees the waiter and notifies under
    // the mutex, which the waiter only gives up inside its wait. Notify with
    // nobody blocked is two atomics.
    class EventCount
    {
    public:
        void Notify()
        {
            m_count.fetch_add(1);
            if (m_waiters.load() > 0)
            {
                std::lock_guard lock(m_mutex);
                m_cv.notify_all();
            }
        }

        uint64_t Count() const
        {
            return m_count.load();
        }

        bool Waiting() const
        {
            return m_waiters.load(std::memory_order_relaxed) > 0;
        }

        // True: an event came since `seen` (or `pred` held); false: the
        // deadline passed first. `seen` becomes the count at the end.
        template<class Pred>
        bool WaitUntil(uint64_t& seen, std::chrono::steady_clock::time_point deadline, Pred pred)
        {
            bool came = m_count.load() != seen;
            if (!came)
            {
                m_waiters.fetch_add(1);
                {
                    std::unique_lock lock(m_mutex);
                    came = m_cv.wait_until(lock, deadline, [&] { return m_count.load() != seen || pred(); });
                }
                m_waiters.fetch_sub(1);
            }
            seen = m_count.load();
            return came;
        }

        template<class Rep, class Period, class Pred>
        bool WaitFor(uint64_t& seen, std::chrono::duration<Rep, Period> timeout, Pred pred)
        {
            return WaitUntil(seen, std::chrono::steady_clock::now() + timeout, pred);
        }

        template<class Rep, class Period>
        bool WaitFor(uint64_t& seen, std::chrono::duration<Rep, Period> timeout)
        {
            return WaitFor(seen, timeout, [] { return false; });
        }

    private:
        std::atomic<uint64_t> m_count{ 0 };
        std::atomic<int> m_waiters{ 0 };
        std::mutex m_mutex;
        std::condition_variable m_cv;
    };

    // Guest memory (physical addresses, the endian bits off) that the vblank
    // interrupt writes and a WAIT_REG_MEM waited on. The vblank thread looks
    // at the wait the command processor is in just before the interrupt and
    // just after it: unmet before and met after, the interrupt wrote it
    // (NoteMet). One such sighting can be a coincidence (a game thread's
    // store at the same time), so an address counts once seen twice running;
    // it is never taken back. Any thread; the command processor asks
    // Contains for each wait it would block.
    class VblankAddresses
    {
    public:
        static constexpr int kSlots = 8;

        static constexpr uint32_t Key(uint32_t poll)
        {
            return (poll & 0x1FFFFFFCu) | 1u;  // | 1: never 0, a free slot
        }

        bool Contains(uint32_t poll) const
        {
            const uint32_t key = Key(poll);
            for (const auto& slot : m_slots)
            {
                const uint32_t v = slot.load(std::memory_order_relaxed);
                if (v == key)
                    return true;
                if (v == 0)
                    return false;
            }
            return false;
        }

        // True when this sighting made `poll` a vblank address.
        bool NoteMet(uint32_t poll)
        {
            const uint32_t key = Key(poll);
            if (Contains(poll) || m_candidate.exchange(key, std::memory_order_relaxed) != key)
                return false;
            for (auto& slot : m_slots)
            {
                uint32_t expected = 0;
                if (slot.compare_exchange_strong(expected, key))
                    return true;
                if (expected == key)
                    return false;
            }
            return false;  // full: it waits as before
        }

    private:
        std::atomic<uint32_t> m_slots[kSlots]{};
        std::atomic<uint32_t> m_candidate{ 0 };
    };

    // The write watch's stall with kCpSync on (kernel/write_watch.cpp
    // WaitForGpu): a guest store waits until the GPU has completed the
    // submission that uses its page. It asks for that submission ONCE
    // (`ask`: the submit request, which wakes the parked command processor),
    // then blocks on `completions` (notified at each completion) until
    // `done` holds, each block at most `slice` (a backstop: a completion seen
    // late, a suspended game's held GPU work), giving up at `giveUp` (the
    // untile wait's bound; time_point::max() for none). Once is enough: the
    // request stays set until the command processor takes it, and every place
    // that takes it submits the recording, which holds the store's
    // submission (recorded before the store faulted). The old loop asked at
    // every 20 us poll: with the command processor parked, each ask woke it
    // to find nothing new to send (the "park storm": on the iPhone ~18,000
    // parks a second while a store waited 12-16 ms a frame for work already
    // sent), and the polls themselves were a timer wake-up each.
    struct StallResult
    {
        bool done = true;     // false: gave up at giveUp
        uint32_t blocks = 0;  // blocks (each a wake-up)
        uint32_t missed = 0;  // blocks that ran out with `done` holding: a notify that never came
    };
    template <class Done, class Ask>
    StallResult BlockUntilDone(EventCount& completions, Done done, Ask ask, std::chrono::steady_clock::time_point giveUp,
        std::chrono::steady_clock::duration slice)
    {
        StallResult r;
        uint64_t seen = completions.Count();  // before the first look: a completion after it moves the count
        ask();
        while (!done())
        {
            const auto now = std::chrono::steady_clock::now();
            if (now >= giveUp)
            {
                r.done = false;
                break;
            }
            r.blocks++;
            const auto until = giveUp - now > slice ? now + slice : giveUp;
            const uint64_t before = seen;
            completions.WaitUntil(seen, until, done);
            // It ran to the end of its slice and found the work done with no
            // completion counted since it looked.
            if (seen == before && done() && std::chrono::steady_clock::now() >= until)
                r.missed++;
        }
        return r;
    }

    // The idle command processor's park: until the recording it left is due
    // (its age), at most `backstop` from `now`.
    inline std::chrono::steady_clock::time_point ParkDeadline(std::chrono::steady_clock::time_point now,
        std::optional<std::chrono::steady_clock::time_point> due, std::chrono::steady_clock::duration backstop)
    {
        const auto until = now + backstop;
        return due && *due < until ? *due : until;
    }

    // The frame hand-over's flag (a big-endian word in guest memory, read
    // as a host load gives it): the worker waits while it is 0, the main
    // thread while it is 1 (the game's own tests, 0x82441BC0 and 0x82441E54).
    enum class HandOverSide
    {
        Worker,
        Main,
    };
    inline bool HandOverMet(HandOverSide side, uint32_t guestWord)
    {
        const uint32_t value = __builtin_bswap32(guestWord);
        return side == HandOverSide::Worker ? value != 0 : value != 1;
    }
}

// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
#pragma once

#include <atomic>
#include <cstdint>

namespace game
{
    struct PauseMenuState
    {
        bool paused = false;
        uint64_t event = 0;

        bool operator==(const PauseMenuState&) const = default;
    };

    class PauseMenuSignal
    {
        // Pause, enable bit and transition number stay coherent across threads.
        std::atomic<uint64_t> m_state{ 0 };

    public:
        bool Enabled() const
        {
            return (m_state.load(std::memory_order_acquire) & 2) != 0;
        }

        void SetEnabled(bool enabled)
        {
            uint64_t state = m_state.load(std::memory_order_acquire);
            while (((state & 2) != 0) != enabled)
            {
                const uint64_t next = (((state >> 2) + 1) << 2) | (enabled ? 2ull : 0ull);
                if (m_state.compare_exchange_weak(state, next, std::memory_order_acq_rel))
                    break;
            }
        }

        PauseMenuState Snapshot() const
        {
            const uint64_t state = m_state.load(std::memory_order_acquire);
            return (state & 2) ? PauseMenuState{ (state & 1) != 0, state >> 2 } : PauseMenuState{};
        }

        // Called on the frontend thread by request handlers, not a pause-state poll.
        // Only package push/switch requests can begin; other requests can prolong it.
        bool Apply(bool openingMenu, int32_t requestsBefore, int32_t requestsAfter, uint64_t expectedEvent = 0)
        {
            uint64_t state = m_state.load(std::memory_order_acquire);
            while ((state & 2) && (!expectedEvent || expectedEvent == (state >> 2)))
            {
                bool paused = (state & 1) != 0;
                if (openingMenu && requestsAfter > requestsBefore)
                    paused = true;
                else if (requestsAfter == 0)
                    paused = false;
                if (((state & 1) != 0) == paused)
                    return false;
                const uint64_t next = (((state >> 2) + 1) << 2) | 2 | uint64_t(paused);
                if (m_state.compare_exchange_weak(state, next, std::memory_order_acq_rel))
                    return true;
            }
            return false;
        }
    };

    inline PauseMenuSignal g_pauseMenuSignal;
}

// The processor's clock for Windows bug reports (clock_text.h says why).
#include "clock_watch.h"
#include "clock_text.h"

#ifdef _WIN32
#include <mutex>
#include <thread>
#include <windows.h>
#endif

namespace report
{
#ifdef _WIN32
    // Windows' performance counters for all processors together, through
    // pdh.dll (looked up, so that a Windows without it still starts). Two
    // collections make a value: the first as the game starts (on its own
    // thread: the counters can take a while to open), the next ones for the
    // report. Whoever finds the lock taken goes without.
    namespace
    {
        struct ClockWatch
        {
            using Handle = HANDLE;
            struct Value  // PDH_FMT_COUNTERVALUE, as a double
            {
                DWORD status;
                double value;
            };
            std::mutex mutex;
            Handle query = nullptr, performance = nullptr, limit = nullptr, frequency = nullptr;
            LONG(WINAPI* collect)(Handle) = nullptr;
            LONG(WINAPI* format)(Handle, DWORD, DWORD*, Value*) = nullptr;

            void Open()
            {
                std::lock_guard lock(mutex);
                HMODULE pdh = query ? nullptr : LoadLibraryExW(L"pdh.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
                if (!pdh)
                    return;
                auto open = reinterpret_cast<LONG(WINAPI*)(const wchar_t*, DWORD_PTR, Handle*)>(GetProcAddress(pdh, "PdhOpenQueryW"));
                auto add = reinterpret_cast<LONG(WINAPI*)(Handle, const wchar_t*, DWORD_PTR, Handle*)>(GetProcAddress(pdh, "PdhAddEnglishCounterW"));
                collect = reinterpret_cast<decltype(collect)>(GetProcAddress(pdh, "PdhCollectQueryData"));
                format = reinterpret_cast<decltype(format)>(GetProcAddress(pdh, "PdhGetFormattedCounterValue"));
                if (!open || !add || !collect || !format || open(nullptr, 0, &query) != 0)
                {
                    query = nullptr;
                    return;
                }
                const auto counter = [&](const wchar_t* path) {
                    Handle h = nullptr;
                    return add(query, path, 0, &h) == 0 ? h : nullptr;
                };
                performance = counter(L"\\Processor Information(_Total)\\% Processor Performance");
                limit = counter(L"\\Processor Information(_Total)\\% Performance Limit");
                frequency = counter(L"\\Processor Information(_Total)\\Processor Frequency");
                collect(query);
            }

            double Read(Handle counter) const
            {
                constexpr DWORD kDouble = 0x200, kNoCap100 = 0x8000;  // PDH_FMT_DOUBLE, PDH_FMT_NOCAP100
                Value v{};
                return counter && format(counter, kDouble | kNoCap100, nullptr, &v) == 0 && v.status <= 1 ? v.value : -1;
            }
        };
        ClockWatch s_clock;
    }

    void StartClockWatch()
    {
        std::thread([] { s_clock.Open(); }).detach();
    }

    std::string ClockText()
    {
        std::unique_lock lock(s_clock.mutex, std::try_to_lock);
        if (!lock || !s_clock.query)
            return {};
        clocktext::Reading r;
        if (s_clock.collect(s_clock.query) == 0)
            r.session = s_clock.Read(s_clock.performance);
        Sleep(250);
        if (s_clock.collect(s_clock.query) == 0)
        {
            r.now = s_clock.Read(s_clock.performance);
            r.limit = s_clock.Read(s_clock.limit);
            r.baseMHz = s_clock.Read(s_clock.frequency);
        }
        return clocktext::Line(r);
    }
#else
    void StartClockWatch() {}
    std::string ClockText() { return {}; }
#endif
}

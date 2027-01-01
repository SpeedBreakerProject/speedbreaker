// The processor clock's line in a Windows bug report (report/clock_text.h).
#include <report/clock_text.h>
#include <report/clock_watch.h>
#include <cstdio>
#include <chrono>
#include <thread>

static int g_failures = 0;
static void Expect(const clocktext::Reading& r, const char* want)
{
    const std::string got = clocktext::Line(r);
    if (got != want)
    {
        printf("FAIL: \"%s\", expected \"%s\"\n", got.c_str(), want);
        g_failures++;
    }
}

int main()
{
    Expect({ 1900, 137.4, 152.6, 100 }, "2.61 GHz on average since the start, 2.90 GHz now (base clock 1.90 GHz)");
    Expect({ 2600, 31, 30, 30 }, "0.81 GHz on average since the start, 0.78 GHz now (base clock 2.60 GHz); held down to 30% of what it can do");
    Expect({ 1900, -1, 100, -1 }, "1.90 GHz now (base clock 1.90 GHz)");
    Expect({ 1900, 50, -1, 99.9 }, "0.95 GHz on average since the start (base clock 1.90 GHz)");
    Expect({ -1, 88, 91, 100 }, "88% on average since the start, 91% now of the base clock");
    Expect({}, "");
    Expect({ 1900, -1, -1, 60 }, "");  // a limit alone says nothing
    Expect({ 1900, 0, 0, 0 }, "");     // counters that read nothing
    // The real counters: Windows alone has a line. A virtual machine may have
    // none of them, so only a line that makes no sense is a fault.
    report::StartClockWatch();
    std::string line;
    for (int i = 0; i < 40 && line.empty(); i++)
    {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        line = report::ClockText();
#ifndef _WIN32
        break;
#endif
    }
    printf("this computer: \"%s\"\n", line.c_str());
#ifdef _WIN32
    if (!line.empty() && (line.find(" now") == std::string::npos || line.find("nan") != std::string::npos))
#else
    if (!line.empty())
#endif
        g_failures++;
    printf(g_failures ? "clock_text_test: %d failure(s)\n" : "clock_text_test: all right\n", g_failures);
    return g_failures != 0;
}

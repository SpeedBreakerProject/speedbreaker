#pragma once
#include <string>

namespace report
{
    // Windows: the processor's clock since the start and now, as a line for a
    // bug report ("" elsewhere, and where Windows doesn't say). Takes a
    // quarter of a second: not on the main thread. StartClockWatch first.
    std::string ClockText();
    void StartClockWatch();
}

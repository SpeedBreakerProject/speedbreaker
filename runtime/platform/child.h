// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING).
//
// Another program, run to its end with its output read (an update's tools:
// tar, hdiutil, ditto, the new version's own --version), or started and left
// to itself (Windows: the update's helper). Never a shell: a fixed list of
// arguments. macOS and Linux: posix/child.cpp; Windows: win32/child.cpp; not
// on iPhone, iPad or Android.
#pragma once

#include <cstddef>
#include <filesystem>
#include <functional>
#include <string>
#include <vector>

namespace platform
{
    struct ChildOptions
    {
        double timeoutSeconds = 120;  // then it is ended
        // Asked several times a second: true ends it.
        std::function<bool()> cancelled;
        // Only PATH (the system's folders), HOME and LC_ALL=C: a system tool
        // whose messages are read. Otherwise this process' own environment.
        bool plainEnvironment = false;
        // Left out of the environment.
        std::vector<std::string> without;
        size_t maxOutput = 16 << 10;  // the rest is read and dropped
    };

    struct ChildRun
    {
        bool started = false;
        bool timedOut = false, cancelled = false;
        int exitCode = -1;    // -1: it didn't end by itself
        std::string output;   // what it wrote, errors too
        std::string error;    // why it didn't start, or how it ended
        bool Ok() const { return started && exitCode == 0; }
    };

    // `program`: its whole path. `args`: what comes after it, in UTF-8. Blocks.
    ChildRun RunChild(const std::filesystem::path& program, const std::vector<std::string>& args, const ChildOptions& options = {});

#ifdef _WIN32
    // Starts it in `folder` and returns: false with `error`.
    bool StartProgram(const std::filesystem::path& program, const std::vector<std::string>& args,
        const std::filesystem::path& folder, std::string& error);
    // Waits for a process to end: true once it has (or isn't there).
    bool WaitForProcess(unsigned long pid, double seconds);
#endif
}

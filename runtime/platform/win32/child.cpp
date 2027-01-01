// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See ../child.h.
#include <platform/child.h>
#include <platform/os.h>

#include <algorithm>
#include <chrono>
#include <format>
#include <string_view>

namespace platform
{
    namespace
    {
        std::wstring Wide(std::string_view text)
        {
            std::wstring out(size_t(MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0)), L'\0');
            MultiByteToWideChar(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()));
            return out;
        }

        // One argument as CommandLineToArgvW and the C runtime read it back:
        // in quotes, backslashes before a quote doubled.
        void Append(std::wstring& line, std::wstring_view arg)
        {
            if (!line.empty())
                line += L' ';
            line += L'"';
            size_t slashes = 0;
            for (const wchar_t c : arg)
            {
                if (c == L'\\')
                {
                    slashes++;
                    continue;
                }
                line.append(c == L'"' ? 2 * slashes + 1 : slashes, L'\\');
                slashes = 0;
                line += c;
            }
            line.append(2 * slashes, L'\\');
            line += L'"';
        }

        std::wstring CommandLine(const std::filesystem::path& program, const std::vector<std::string>& args)
        {
            std::wstring line;
            Append(line, program.native());
            for (const std::string& a : args)
                Append(line, Wide(a));
            return line;
        }

        // This process' environment without some names (a block of
        // "NAME=value" strings, each ended by a zero, and a zero).
        std::wstring Environment(const std::vector<std::string>& without)
        {
            std::wstring out;
            wchar_t* all = GetEnvironmentStringsW();
            for (const wchar_t* e = all; e && *e; e += wcslen(e) + 1)
            {
                const std::wstring_view entry(e);
                const std::wstring name(entry.substr(0, entry.find(L'=', 1)));
                if (std::ranges::none_of(without, [&](const std::string& w) { return _wcsicmp(Wide(w).c_str(), name.c_str()) == 0; }))
                    out.append(entry).push_back(L'\0');
            }
            if (all)
                FreeEnvironmentStringsW(all);
            out.push_back(L'\0');
            return out;
        }

        std::string Why(DWORD error)
        {
            return std::format("Windows error {}", error);
        }
    }

    ChildRun RunChild(const std::filesystem::path& program, const std::vector<std::string>& args, const ChildOptions& options)
    {
        using Clock = std::chrono::steady_clock;
        ChildRun run;
        SECURITY_ATTRIBUTES inherit{ sizeof(inherit), nullptr, TRUE };
        HANDLE read = nullptr, write = nullptr;
        if (!CreatePipe(&read, &write, &inherit, 0))
        {
            run.error = Why(GetLastError());
            return run;
        }
        SetHandleInformation(read, HANDLE_FLAG_INHERIT, 0);
        HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0, nullptr);

        // Only these two handles go to it, none of the game's own.
        SIZE_T size = 0;
        InitializeProcThreadAttributeList(nullptr, 1, 0, &size);
        std::vector<char> memory(size);
        auto* attributes = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(memory.data());
        HANDLE handles[] = { write, nul };
        InitializeProcThreadAttributeList(attributes, 1, 0, &size);
        UpdateProcThreadAttribute(attributes, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, handles, sizeof(handles), nullptr, nullptr);
        STARTUPINFOEXW start{};
        start.StartupInfo.cb = sizeof(start);
        start.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
        start.StartupInfo.hStdInput = nul;
        start.StartupInfo.hStdOutput = start.StartupInfo.hStdError = write;
        start.lpAttributeList = attributes;
        std::wstring line = CommandLine(program, args), environment = Environment(options.without);
        PROCESS_INFORMATION process{};
        const BOOL created = CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT, environment.data(), nullptr,
            &start.StartupInfo, &process);
        const DWORD error = created ? 0 : GetLastError();
        DeleteProcThreadAttributeList(attributes);
        CloseHandle(write);
        if (nul != INVALID_HANDLE_VALUE)
            CloseHandle(nul);
        if (!created)
        {
            CloseHandle(read);
            run.error = Why(error);
            return run;
        }
        run.started = true;
        CloseHandle(process.hThread);

        const auto deadline = Clock::now() + std::chrono::duration<double>(options.timeoutSeconds);
        char buffer[16384];
        auto drain = [&] {
            DWORD there = 0, n = 0;
            while (PeekNamedPipe(read, nullptr, 0, nullptr, &there, nullptr) && there &&
                   ReadFile(read, buffer, std::min<DWORD>(there, sizeof(buffer)), &n, nullptr) && n)
                run.output.append(buffer, std::min(size_t(n), options.maxOutput - std::min(options.maxOutput, run.output.size())));
        };
        while (WaitForSingleObject(process.hProcess, 50) == WAIT_TIMEOUT)
        {
            drain();
            run.timedOut = Clock::now() >= deadline;
            run.cancelled = !run.timedOut && options.cancelled && options.cancelled();
            if (run.timedOut || run.cancelled)
            {
                TerminateProcess(process.hProcess, 1);
                WaitForSingleObject(process.hProcess, 5000);
                break;
            }
        }
        drain();
        CloseHandle(read);
        DWORD code = 0;
        if (run.timedOut)
            run.error = std::format("still running after {:.0f} s", options.timeoutSeconds);
        else if (run.cancelled)
            run.error = "cancelled";
        else if (GetExitCodeProcess(process.hProcess, &code))
        {
            run.exitCode = int(code);
            if (code >= 0xC0000000)  // it crashed, or Windows couldn't load it
                run.error = std::format("ended with 0x{:08X}", code);
        }
        CloseHandle(process.hProcess);
        return run;
    }

    bool StartProgram(const std::filesystem::path& program, const std::vector<std::string>& args,
        const std::filesystem::path& folder, std::string& error)
    {
        STARTUPINFOW start{};
        start.cb = sizeof(start);
        PROCESS_INFORMATION process{};
        std::wstring line = CommandLine(program, args);
        if (!CreateProcessW(program.c_str(), line.data(), nullptr, nullptr, FALSE, 0, nullptr, folder.c_str(), &start, &process))
        {
            error = Why(GetLastError());
            return false;
        }
        // The one that is started may come to the front, as this one is there.
        AllowSetForegroundWindow(process.dwProcessId);
        CloseHandle(process.hThread);
        CloseHandle(process.hProcess);
        return true;
    }

    bool WaitForProcess(unsigned long pid, double seconds)
    {
        HANDLE process = OpenProcess(SYNCHRONIZE, FALSE, pid);
        if (!process)
            return true;
        const bool ended = WaitForSingleObject(process, DWORD(seconds * 1000)) == WAIT_OBJECT_0;
        CloseHandle(process);
        return ended;
    }
}

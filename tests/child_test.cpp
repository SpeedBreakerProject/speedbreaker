// Tests for platform/child.h: another program's output, exit code, arguments,
// environment, time limit, and that none of this one's open files reach it.
// The program is this test itself. From the repo root (macOS, Linux):
//   clang++ -std=c++20 -O2 -Iruntime tests/child_test.cpp runtime/platform/posix/child.cpp -o build/child_test
#include <platform/child.h>

#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>
#include <thread>

#ifdef _WIN32
#include <platform/os.h>
#include <io.h>
#include <process.h>
#else
#include <fcntl.h>
#include <unistd.h>
#endif

static int g_failures = 0;
#define CHECK(cond, ...) do { if (!(cond)) { g_failures++; \
    printf("  FAIL %s:%d: %s: ", __FILE__, __LINE__, #cond); \
    printf(__VA_ARGS__); printf("\n"); } } while (0)

static int Child(int argc, char** argv)
{
    const std::string what = argv[2];
    if (what == "args")
        for (int i = 3; i < argc; i++)
            printf("<%s>", argv[i]);
    else if (what == "both")
    {
        printf("out ");
        fflush(stdout);
        fprintf(stderr, "err");
    }
    else if (what == "long")
        for (int i = 0; i < 200000; i++)
            printf("0123456789");
    else if (what == "sleep")
    {
        printf("started");
        fflush(stdout);
        std::this_thread::sleep_for(std::chrono::seconds(30));
    }
    else if (what == "env")
        printf("%s|%s", std::getenv("SB_ONE") ? std::getenv("SB_ONE") : "-", std::getenv("SB_TWO") ? std::getenv("SB_TWO") : "-");
#ifndef _WIN32
    else if (what == "files")
        for (int fd = 0; fd < 256; fd++)
            if (fcntl(fd, F_GETFD) != -1)
                printf("%d ", fd);
#endif
    return what == "code" ? 7 : 0;
}

int main(int argc, char** argv)
{
    if (argc > 2 && std::string(argv[1]) == "--child")
        return Child(argc, argv);
    const std::filesystem::path self = std::filesystem::absolute(argv[0]);
    auto run = [&](std::vector<std::string> args, platform::ChildOptions options = {}) {
        args.insert(args.begin(), "--child");
        return platform::RunChild(self, args, options);
    };
    platform::ChildRun r = run({ "args", "a b", "", "\"q\"", "back\\", "\\\\\"x", "$HOME", "*" });
    CHECK(r.Ok() && r.output == "<a b><><\"q\"><back\\><\\\\\"x><$HOME><*>", "arguments: %s (%s)", r.output.c_str(), r.error.c_str());
    // (The game's own manifest makes argv UTF-8 on Windows; this test has none.)
#ifdef _WIN32
    if (GetACP() == CP_UTF8)
#endif
    {
        r = run({ "args", "ü 速" });
        CHECK(r.Ok() && r.output == "<ü 速>", "other letters: %s (%s)", r.output.c_str(), r.error.c_str());
    }
    r = run({ "both" });
    CHECK(r.Ok() && r.output == "out err", "what it says: %s", r.output.c_str());
    r = run({ "code" });
    CHECK(r.started && !r.Ok() && r.exitCode == 7, "its exit code: %d", r.exitCode);
    r = run({ "long" });
    CHECK(r.Ok() && r.output.size() == 16384, "two million characters, %zu kept", r.output.size());

    auto start = std::chrono::steady_clock::now();
    auto seconds = [&] { return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(); };
    platform::ChildOptions options;
    options.timeoutSeconds = 0.5;
    r = run({ "sleep" }, options);
    CHECK(r.timedOut && !r.Ok() && r.exitCode == -1 && r.output == "started" && seconds() < 5, "the time limit: %.1f s, %s", seconds(), r.error.c_str());
    options = {};
    options.cancelled = [&] { return seconds() > 1; };
    r = run({ "sleep" }, options);
    CHECK(r.cancelled && !r.Ok() && seconds() < 5, "cancelled: %.1f s", seconds());

#ifdef _WIN32
    _putenv("SB_ONE=1");
    _putenv("SB_TWO=2");
#else
    setenv("SB_ONE", "1", 1);
    setenv("SB_TWO", "2", 1);
#endif
    options = {};
    CHECK(run({ "env" }).output == "1|2", "the environment");
    options.without = { "SB_TWO" };
    r = run({ "env" }, options);
    CHECK(r.output == "1|-", "a name left out: %s", r.output.c_str());
#ifndef _WIN32
    options = {};
    options.plainEnvironment = true;
    r = run({ "env" }, options);
    CHECK(r.output == "-|-", "the plain environment: %s", r.output.c_str());
    const int open = ::open("/dev/null", O_RDONLY), high = dup2(open, 100);
    r = run({ "files" });
    CHECK(high == 100 && (r.output == "0 1 2 "), "the files open in it: %s", r.output.c_str());
#endif
    r = platform::RunChild(self.parent_path() / "no such program", {});
    CHECK(!r.started && !r.Ok() && !r.error.empty(), "a program that isn't there");
    printf("%s\n", g_failures ? "FAILED" : "all passed");
    return g_failures != 0;
}

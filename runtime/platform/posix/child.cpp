// SpeedBreaker runtime. GPL-3.0-or-later (see COPYING). See ../child.h.
#include <platform/child.h>

#ifdef __APPLE__
#include <TargetConditionals.h>
#endif

#if !defined(__ANDROID__) && !(defined(__APPLE__) && TARGET_OS_IPHONE)

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <format>
#include <poll.h>
#include <spawn.h>
#include <string_view>
#include <sys/wait.h>
#include <unistd.h>

#ifdef __APPLE__
#include <crt_externs.h>
#define environ (*_NSGetEnviron())
#else
extern char** environ;
#endif

namespace platform
{
    ChildRun RunChild(const std::filesystem::path& program, const std::vector<std::string>& args, const ChildOptions& options)
    {
        using Clock = std::chrono::steady_clock;
        ChildRun run;
        std::vector<std::string> words = { program.string() };
        words.insert(words.end(), args.begin(), args.end());
        std::vector<char*> argv;
        for (std::string& w : words)
            argv.push_back(w.data());
        argv.push_back(nullptr);

        std::vector<std::string> env;
        if (options.plainEnvironment)
        {
            env = { "PATH=/usr/bin:/bin:/usr/sbin:/sbin", "LC_ALL=C" };
            if (const char* home = std::getenv("HOME"))
                env.push_back(std::string("HOME=") + home);
        }
        else
            for (char** e = environ; e && *e; e++)
            {
                const std::string_view entry(*e), name = entry.substr(0, entry.find('='));
                if (std::ranges::find(options.without, name) == options.without.end())
                    env.emplace_back(entry);
            }
        std::vector<char*> envp;
        for (std::string& e : env)
            envp.push_back(e.data());
        envp.push_back(nullptr);

        int fds[2];
        if (pipe(fds) != 0)
        {
            run.error = std::format("pipe: {}", std::strerror(errno));
            return run;
        }
        for (int fd : fds)
            fcntl(fd, F_SETFD, FD_CLOEXEC);
        posix_spawn_file_actions_t actions;
        posix_spawn_file_actions_init(&actions);
        posix_spawn_file_actions_addopen(&actions, 0, "/dev/null", O_RDONLY, 0);
        posix_spawn_file_actions_adddup2(&actions, fds[1], 1);
        posix_spawn_file_actions_adddup2(&actions, fds[1], 2);
        short flags = POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF;
        // None of the game's own files stays open in it.
#ifdef __APPLE__
        flags |= POSIX_SPAWN_CLOEXEC_DEFAULT;
#elif defined(__GLIBC__) && (__GLIBC__ > 2 || (__GLIBC__ == 2 && __GLIBC_MINOR__ >= 34))
        posix_spawn_file_actions_addclosefrom_np(&actions, 3);
#endif
        posix_spawnattr_t attr;
        posix_spawnattr_init(&attr);
        sigset_t none, all;
        sigemptyset(&none);
        sigfillset(&all);
        posix_spawnattr_setsigmask(&attr, &none);
        posix_spawnattr_setsigdefault(&attr, &all);
        posix_spawnattr_setflags(&attr, flags);
        pid_t pid = -1;
        const int failed = posix_spawn(&pid, words[0].c_str(), &actions, &attr, argv.data(), envp.data());
        posix_spawn_file_actions_destroy(&actions);
        posix_spawnattr_destroy(&attr);
        close(fds[1]);
        if (failed)
        {
            close(fds[0]);
            run.error = std::strerror(failed);
            return run;
        }
        run.started = true;
        fcntl(fds[0], F_SETFL, O_NONBLOCK);

        // Until it has ended: a program it left running may keep the pipe open.
        const auto deadline = Clock::now() + std::chrono::duration<double>(options.timeoutSeconds);
        int status = 0;
        bool ended = false, open = true;
        char buffer[16384];
        auto drain = [&] {
            while (open)
            {
                const ssize_t n = read(fds[0], buffer, sizeof(buffer));
                if (n > 0)
                    run.output.append(buffer, std::min(size_t(n), options.maxOutput - std::min(options.maxOutput, run.output.size())));
                else if (n == 0)
                    open = false;
                else if (errno != EINTR)
                {
                    open = errno == EAGAIN;
                    return;
                }
            }
        };
        while (!ended)
        {
            if (open)
            {
                pollfd p{ fds[0], POLLIN, 0 };
                poll(&p, 1, 100);
                drain();
            }
            else
                usleep(20'000);
            const pid_t r = waitpid(pid, &status, WNOHANG);
            ended = r == pid || (r < 0 && errno != EINTR);
            if (ended)
                break;
            run.timedOut = Clock::now() >= deadline;
            run.cancelled = !run.timedOut && options.cancelled && options.cancelled();
            if (run.timedOut || run.cancelled)
            {
                kill(pid, SIGKILL);
                while (waitpid(pid, &status, 0) < 0 && errno == EINTR)
                    ;
                ended = true;
            }
        }
        drain();
        close(fds[0]);
        if (run.timedOut)
            run.error = std::format("still running after {:.0f} s", options.timeoutSeconds);
        else if (run.cancelled)
            run.error = "cancelled";
        else if (WIFEXITED(status))
            run.exitCode = WEXITSTATUS(status);
        else if (WIFSIGNALED(status))
            run.error = std::format("ended by signal {}", WTERMSIG(status));
        return run;
    }
}

#endif

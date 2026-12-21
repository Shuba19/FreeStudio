#include "Process.hpp"

#include <cerrno>
#include <chrono>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

extern char** environ;

namespace freestudio::plugins::detail {

pid_t spawn(const std::vector<std::string>& argv, const std::vector<std::pair<int, int>>& fdMap)
{
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    for (auto [parentFd, childFd] : fdMap) {
        // glibc clears FD_CLOEXEC when parentFd == childFd, as POSIX now requires.
        posix_spawn_file_actions_adddup2(&actions, parentFd, childFd);
    }
    posix_spawnattr_t attr;
    posix_spawnattr_init(&attr);
    // Children start in their own process group so a Ctrl+C in a terminal reaches the DAW
    // first, and the DAW decides how to shut plugins down.
    posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETPGROUP);
    posix_spawnattr_setpgroup(&attr, 0);

    std::vector<char*> args;
    for (const auto& a : argv)
        args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);

    pid_t pid = -1;
    const int rc = posix_spawn(&pid, args[0], &actions, &attr, args.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    posix_spawnattr_destroy(&attr);
    return rc == 0 ? pid : -1;
}

RunResult runWithTimeout(const std::vector<std::string>& argv, int timeoutMs, bool keepStderr)
{
    RunResult r;
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) != 0) {
        r.exited = true;
        r.exitCode = 127;
        return r;
    }
    std::vector<std::pair<int, int>> map{{fds[1], STDOUT_FILENO}};
    const int devnull = keepStderr ? -1 : open("/dev/null", O_WRONLY | O_CLOEXEC);
    if (devnull >= 0)
        map.emplace_back(devnull, STDERR_FILENO);
    const pid_t pid = spawn(argv, map);
    close(fds[1]);
    if (devnull >= 0)
        close(devnull);
    if (pid < 0) {
        close(fds[0]);
        r.exited = true;
        r.exitCode = 127;
        return r;
    }

    using clock = std::chrono::steady_clock;
    const auto deadline = clock::now() + std::chrono::milliseconds(timeoutMs);
    char buf[4096];
    while (true) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - clock::now()).count();
        if (left <= 0) {
            r.timedOut = true;
            kill(pid, SIGKILL);
            break;
        }
        pollfd p{fds[0], POLLIN, 0};
        const int n = poll(&p, 1, static_cast<int>(left));
        if (n < 0 && errno == EINTR)
            continue;
        if (n == 0)
            continue;  // loop re-checks the deadline
        const auto got = read(fds[0], buf, sizeof buf);
        if (got <= 0)
            break;  // EOF: child closed stdout (normally because it exited)
        r.output.append(buf, static_cast<std::size_t>(got));
        if (r.output.size() > (16u << 20)) {  // a scan never needs 16 MB of output
            kill(pid, SIGKILL);
            break;
        }
    }
    close(fds[0]);

    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {
    }
    if (WIFEXITED(status)) {
        r.exited = true;
        r.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        r.signal = WTERMSIG(status);
    }
    return r;
}

std::string describeFailure(const RunResult& r, int timeoutMs)
{
    if (r.timedOut)
        return "timed out after " + std::to_string(timeoutMs / 1000.0).substr(0, 4) + " s";
    if (r.signal)
    {
        const char* name = sigabbrev_np(r.signal);
        return "crashed (signal " + std::to_string(r.signal) + (name ? std::string(", SIG") + name : "") + ")";
    }
    if (r.exited && r.exitCode != 0)
        return "exited with code " + std::to_string(r.exitCode);
    return "ok";
}

} // namespace freestudio::plugins::detail

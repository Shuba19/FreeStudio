#pragma once
// Small POSIX process helpers shared by the scanner and the sandbox. Internal to the module.

#include <string>
#include <sys/types.h>
#include <utility>
#include <vector>

namespace freestudio::plugins::detail {

/// Starts `argv[0]` with the given (parentFd, childFd) pairs mapped into the child.
/// Every other descriptor is closed in the child (they are opened with O_CLOEXEC).
/// Returns -1 on failure.
pid_t spawn(const std::vector<std::string>& argv, const std::vector<std::pair<int, int>>& fdMap);

struct RunResult {
    std::string output;      // everything the child wrote to stdout
    bool timedOut = false;
    bool exited = false;     // normal exit
    int exitCode = 0;
    int signal = 0;          // non-zero if killed by a signal
};

/// Runs a child, collects stdout, kills it (SIGKILL) after timeoutMs.
/// keepStderr = false sends the child's stderr to /dev/null.
RunResult runWithTimeout(const std::vector<std::string>& argv, int timeoutMs, bool keepStderr = true);

/// "crashed (signal 11, SIGSEGV)", "timed out after 15 s", "exited with code 3".
std::string describeFailure(const RunResult& r, int timeoutMs);

} // namespace freestudio::plugins::detail

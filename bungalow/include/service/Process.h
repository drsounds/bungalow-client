#pragma once

#include <string>
#include <vector>

namespace space {
namespace service {

/// What a finished command left behind.
struct ProcessResult {
    /// The exit code; -1 when the command couldn't be started or was stopped
    /// after the timeout (`error` then says which).
    int exitCode = -1;
    std::string out;
    std::string err;
    std::string error;

    bool ok() const { return exitCode == 0; }
    /// What went wrong, for the user: `error`, else the last lines of `err`
    /// (or `out`), else the exit code.
    std::string message() const;
};

/// Runs `argv` (argv[0] is looked up on the PATH) with no window and no
/// input, and waits for it, at most `timeoutSeconds`, after which it is
/// stopped. Blocks: call it on a background thread.
ProcessResult runProcess(const std::vector<std::string>& argv, int timeoutSeconds = 120);

} // namespace service
} // namespace space

#ifndef BUNGALOW_WSL_MOPIDY_HOST_H
#define BUNGALOW_WSL_MOPIDY_HOST_H

#include <mutex>
#include <string>

namespace space {
namespace win {

/// Runs a Mopidy server inside WSL for as long as the application does.
///
/// It starts `wsl.exe --exec sh -lc "exec <command>"` with no window, in a job
/// that ends with the application, so Mopidy doesn't outlive a crashed
/// client. Mopidy's HTTP extension then answers on the Windows side's
/// localhost (WSL's localhost forwarding), and it plays through WSLg's audio.
///
/// Thread safe.
class WslMopidyHost {
public:
    WslMopidyHost() = default;
    ~WslMopidyHost();

    WslMopidyHost(const WslMopidyHost&) = delete;
    WslMopidyHost& operator=(const WslMopidyHost&) = delete;

    /// Starts @p command (default "mopidy") in the WSL distribution @p distro
    /// (the default one when empty), unless this host started it already and
    /// it still runs. False when wsl.exe can't be run; @p error says why.
    bool start(const std::string& distro, const std::string& command, std::string* error = nullptr);

    /// Ends what start() began.
    void stop();

    bool isRunning();
    /// What wsl.exe exited with, or -1 while it runs or when none was started.
    long exitCode();

    /// The command line start() runs, for a distribution and command.
    static std::wstring commandLine(const std::string& distro, const std::string& command);

private:
    std::mutex m_mutex;
    void* m_process = nullptr; // HANDLE
    void* m_job = nullptr;     // HANDLE
};

} // namespace win
} // namespace space

#endif

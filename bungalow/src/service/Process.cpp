#include "service/Process.h"

#include <chrono>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <thread>
#else
#include <cerrno>
#include <csignal>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

namespace space {
namespace service {

std::string ProcessResult::message() const {
    if (!error.empty()) return error;
    // The last few lines say what went wrong; progress output comes before.
    auto tail = [](const std::string& text) {
        std::vector<std::string> lines;
        size_t begin = 0;
        while (begin <= text.size()) {
            size_t end = text.find('\n', begin);
            if (end == std::string::npos) end = text.size();
            std::string line = text.substr(begin, end - begin);
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
            if (!line.empty()) lines.push_back(line);
            begin = end + 1;
        }
        std::string out;
        for (size_t i = lines.size() > 3 ? lines.size() - 3 : 0; i < lines.size(); ++i)
            out += (out.empty() ? "" : "\n") + lines[i];
        return out;
    };
    std::string text = tail(err);
    if (text.empty()) text = tail(out);
    return text.empty() ? "the command failed (exit code " + std::to_string(exitCode) + ")" : text;
}

#ifdef _WIN32

namespace {

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(static_cast<size_t>(size), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &wide[0], size);
    return wide;
}

// One argument as CommandLineToArgvW and the C runtime read it back.
std::wstring quoteArgument(const std::wstring& arg) {
    if (!arg.empty() && arg.find_first_of(L" \t\n\v\"") == std::wstring::npos) return arg;
    std::wstring quoted = L"\"";
    for (size_t i = 0;; ++i) {
        size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++i;
            ++backslashes;
        }
        if (i == arg.size()) {
            quoted.append(backslashes * 2, L'\\');
            break;
        }
        if (arg[i] == L'"') {
            quoted.append(backslashes * 2 + 1, L'\\');
            quoted.push_back(L'"');
        } else {
            quoted.append(backslashes, L'\\');
            quoted.push_back(arg[i]);
        }
    }
    quoted.push_back(L'"');
    return quoted;
}

std::string readAll(HANDLE pipe) {
    std::string text;
    char buffer[4096];
    DWORD read = 0;
    while (ReadFile(pipe, buffer, sizeof buffer, &read, nullptr) && read > 0) text.append(buffer, read);
    return text;
}

} // namespace

ProcessResult runProcess(const std::vector<std::string>& argv, int timeoutSeconds) {
    ProcessResult result;
    if (argv.empty()) {
        result.error = "No command to run.";
        return result;
    }
    std::wstring line;
    for (const auto& arg : argv) line += (line.empty() ? L"" : L" ") + quoteArgument(widen(arg));

    SECURITY_ATTRIBUTES inherit{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE outRead = nullptr, outWrite = nullptr, errRead = nullptr, errWrite = nullptr;
    if (!CreatePipe(&outRead, &outWrite, &inherit, 0) || !CreatePipe(&errRead, &errWrite, &inherit, 0)) {
        result.error = "Could not run " + argv[0] + " (no pipe)";
        return result;
    }
    SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0);
    SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0);
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &inherit, OPEN_EXISTING, 0,
                             nullptr);

    STARTUPINFOW startup{};
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = nul;
    startup.hStdOutput = outWrite;
    startup.hStdError = errWrite;
    PROCESS_INFORMATION process{};
    const BOOL created = CreateProcessW(nullptr, &line[0], nullptr, nullptr, TRUE, CREATE_NO_WINDOW, nullptr,
                                        nullptr, &startup, &process);
    const DWORD startError = GetLastError();
    CloseHandle(outWrite);
    CloseHandle(errWrite);
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!created) {
        CloseHandle(outRead);
        CloseHandle(errRead);
        result.error = startError == ERROR_FILE_NOT_FOUND
                           ? argv[0] + " was not found. Is it installed and on the PATH?"
                           : "Could not run " + argv[0] + " (error " + std::to_string(startError) + ")";
        return result;
    }
    // Both pipes are drained at once, so a command that fills one can't stall.
    std::thread errReader([&] { result.err = readAll(errRead); });
    std::thread outReader([&] { result.out = readAll(outRead); });
    const DWORD waited = WaitForSingleObject(
        process.hProcess, timeoutSeconds > 0 ? static_cast<DWORD>(timeoutSeconds) * 1000 : INFINITE);
    if (waited == WAIT_TIMEOUT) {
        TerminateProcess(process.hProcess, 1);
        WaitForSingleObject(process.hProcess, INFINITE);
        result.error = argv[0] + " took too long and was stopped.";
    }
    outReader.join();
    errReader.join();
    DWORD exitCode = 1;
    GetExitCodeProcess(process.hProcess, &exitCode);
    result.exitCode = waited == WAIT_TIMEOUT ? -1 : static_cast<int>(exitCode);
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    CloseHandle(outRead);
    CloseHandle(errRead);
    return result;
}

#else

ProcessResult runProcess(const std::vector<std::string>& argv, int timeoutSeconds) {
    ProcessResult result;
    if (argv.empty()) {
        result.error = "No command to run.";
        return result;
    }
    int outPipe[2], errPipe[2], failPipe[2];
    if (pipe(outPipe) != 0 || pipe(errPipe) != 0 || pipe(failPipe) != 0) {
        result.error = "Could not run " + argv[0] + " (no pipe)";
        return result;
    }
    fcntl(failPipe[1], F_SETFD, FD_CLOEXEC);
    std::vector<char*> args;
    for (const auto& arg : argv) args.push_back(const_cast<char*>(arg.c_str()));
    args.push_back(nullptr);

    const pid_t pid = fork();
    if (pid == 0) {
        const int nul = open("/dev/null", O_RDONLY);
        dup2(nul, 0);
        dup2(outPipe[1], 1);
        dup2(errPipe[1], 2);
        close(outPipe[0]);
        close(errPipe[0]);
        close(failPipe[0]);
        execvp(args[0], args.data());
        const int code = errno;
        (void)!write(failPipe[1], &code, sizeof code);
        _exit(127);
    }
    close(outPipe[1]);
    close(errPipe[1]);
    close(failPipe[1]);
    if (pid < 0) {
        close(outPipe[0]);
        close(errPipe[0]);
        close(failPipe[0]);
        result.error = "Could not run " + argv[0];
        return result;
    }
    int execError = 0;
    const bool failed = read(failPipe[0], &execError, sizeof execError) == static_cast<ssize_t>(sizeof execError);
    close(failPipe[0]);

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(timeoutSeconds);
    pollfd fds[2] = {{outPipe[0], POLLIN, 0}, {errPipe[0], POLLIN, 0}};
    std::string* sinks[2] = {&result.out, &result.err};
    int remaining = 2;
    bool timedOut = false;
    while (remaining > 0) {
        int wait = -1;
        if (timeoutSeconds > 0) {
            const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                deadline - std::chrono::steady_clock::now()).count();
            if (left <= 0) {
                timedOut = true;
                kill(pid, SIGKILL);
                break;
            }
            wait = static_cast<int>(left);
        }
        if (poll(fds, 2, wait) < 0 && errno != EINTR) break;
        for (int i = 0; i < 2; ++i) {
            if (fds[i].fd < 0 || !(fds[i].revents & (POLLIN | POLLHUP | POLLERR))) continue;
            char buffer[4096];
            const ssize_t n = read(fds[i].fd, buffer, sizeof buffer);
            if (n > 0) {
                sinks[i]->append(buffer, static_cast<size_t>(n));
            } else {
                close(fds[i].fd);
                fds[i].fd = -1;
                --remaining;
            }
        }
    }
    for (auto& fd : fds)
        if (fd.fd >= 0) close(fd.fd);
    int status = 0;
    while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (failed) {
        result.error = execError == ENOENT ? argv[0] + " was not found. Is it installed and on the PATH?"
                                           : "Could not run " + argv[0] + ": " + std::strerror(execError);
        return result;
    }
    if (timedOut) {
        result.error = argv[0] + " took too long and was stopped.";
        return result;
    }
    result.exitCode = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    return result;
}

#endif

} // namespace service
} // namespace space

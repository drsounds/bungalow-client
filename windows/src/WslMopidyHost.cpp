#include <Windows.h>

#include "WslMopidyHost.h"

namespace space {
namespace win {
namespace {

std::wstring widen(const std::string& text) {
    if (text.empty()) return {};
    const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), nullptr, 0);
    std::wstring wide(length > 0 ? length : 0, L'\0');
    if (length > 0) MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(text.size()), &wide[0], length);
    return wide;
}

/// @p text as one command-line argument, the way CommandLineToArgvW reads it back.
std::wstring quote(const std::wstring& text) {
    std::wstring quoted = L"\"";
    std::size_t backslashes = 0;
    for (const wchar_t c : text) {
        if (c == L'\\') {
            ++backslashes;
            continue;
        }
        if (c == L'"') quoted.append(backslashes * 2 + 1, L'\\');
        else quoted.append(backslashes, L'\\');
        backslashes = 0;
        quoted += c;
    }
    quoted.append(backslashes * 2, L'\\');
    return quoted + L"\"";
}

std::string lastError(const char* what) {
    return std::string(what) + " (error " + std::to_string(GetLastError()) + ")";
}

} // namespace

std::wstring WslMopidyHost::commandLine(const std::string& distro, const std::string& command) {
    std::wstring line = L"wsl.exe";
    // wsl.exe takes quotes around the name as part of it, so only a name with a space gets them.
    if (!distro.empty())
        line += L" -d " + (distro.find(' ') == std::string::npos ? widen(distro) : quote(widen(distro)));
    // A login shell, so a Mopidy installed under ~/.local/bin is found too.
    line += L" --exec sh -lc " + quote(widen("exec " + (command.empty() ? std::string("mopidy") : command)));
    return line;
}

WslMopidyHost::~WslMopidyHost() {
    stop();
}

bool WslMopidyHost::isRunning() {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_process && WaitForSingleObject(m_process, 0) == WAIT_TIMEOUT;
}

long WslMopidyHost::exitCode() {
    std::lock_guard<std::mutex> lock(m_mutex);
    DWORD code = 0;
    if (!m_process || !GetExitCodeProcess(m_process, &code) || code == STILL_ACTIVE) return -1;
    return static_cast<long>(code);
}

bool WslMopidyHost::start(const std::string& distro, const std::string& command, std::string* error) {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_process && WaitForSingleObject(m_process, 0) == WAIT_TIMEOUT) return true;
    if (m_process) { CloseHandle(m_process); m_process = nullptr; }
    if (m_job) { CloseHandle(m_job); m_job = nullptr; }

    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof(limits));
    }

    // wsl.exe wants standard handles, even if nothing is read or written.
    SECURITY_ATTRIBUTES inheritable{sizeof(inheritable), nullptr, TRUE};
    HANDLE nul = CreateFileW(L"NUL", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                             &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    std::wstring line = commandLine(distro, command);
    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    if (nul != INVALID_HANDLE_VALUE) {
        startup.dwFlags = STARTF_USESTDHANDLES;
        startup.hStdInput = startup.hStdOutput = startup.hStdError = nul;
    }
    PROCESS_INFORMATION process{};
    const BOOL created = CreateProcessW(nullptr, &line[0], nullptr, nullptr, nul != INVALID_HANDLE_VALUE,
                                        CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &startup, &process);
    const std::string failure = created ? std::string() : lastError("Could not run wsl.exe");
    if (nul != INVALID_HANDLE_VALUE) CloseHandle(nul);
    if (!created) {
        if (error) *error = failure;
        if (job) CloseHandle(job);
        return false;
    }
    // In the job before it runs, so nothing it starts escapes.
    if (job) AssignProcessToJobObject(job, process.hProcess);
    ResumeThread(process.hThread);
    CloseHandle(process.hThread);
    m_process = process.hProcess;
    m_job = job;
    return true;
}

void WslMopidyHost::stop() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_job) {
        TerminateJobObject(static_cast<HANDLE>(m_job), 0);
        CloseHandle(m_job);
        m_job = nullptr;
    } else if (m_process) {
        TerminateProcess(static_cast<HANDLE>(m_process), 0);
    }
    if (m_process) {
        CloseHandle(m_process);
        m_process = nullptr;
    }
}

} // namespace win
} // namespace space

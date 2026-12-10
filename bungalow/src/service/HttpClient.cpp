#include "service/HttpClient.h"

#include <cstddef>

#ifdef _WIN32
#include <Windows.h>
#include <winhttp.h>
#include <vector>
#else
#include <cstdlib>
#include <spawn.h>
#include <vector>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace space {
namespace service {

namespace {

// Far more than any catalogue page; stops a runaway response.
constexpr std::size_t kMaxBody = 8 * 1024 * 1024;

#ifdef _WIN32

std::wstring widen(const std::string& s) {
    if (s.empty()) return {};
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0);
    std::wstring w(n > 0 ? n : 0, L'\0');
    if (n > 0) MultiByteToWideChar(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), &w[0], n);
    return w;
}

struct Handle {
    HINTERNET h = nullptr;
    ~Handle() { if (h) WinHttpCloseHandle(h); }
};

HttpResponse failed(const char* step) {
    HttpResponse r;
    r.error = std::string(step) + " failed (" + std::to_string(GetLastError()) + ")";
    return r;
}

#endif

} // namespace

#ifdef _WIN32

static HttpResponse performRequest(const wchar_t* method, const std::string& url, const std::string* body,
                            const std::string& contentType, const std::string& userAgent,
                            const std::string& accept, int timeoutSeconds,
                            const std::vector<std::string>& headers) {
    const std::wstring wurl = widen(url);
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.dwSchemeLength = parts.dwHostNameLength = parts.dwUrlPathLength = parts.dwExtraInfoLength =
        static_cast<DWORD>(-1);
    if (!WinHttpCrackUrl(wurl.c_str(), 0, 0, &parts)) return failed("Reading the URL");

    const std::wstring host(parts.lpszHostName, parts.dwHostNameLength);
    std::wstring path(parts.lpszUrlPath, parts.dwUrlPathLength);
    path.append(parts.lpszExtraInfo, parts.dwExtraInfoLength);
    if (path.empty()) path = L"/";

    Handle session, connection, request;
    session.h = WinHttpOpen(widen(userAgent).c_str(), WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                            WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session.h) return failed("Opening a session");
    const int ms = timeoutSeconds * 1000;
    WinHttpSetTimeouts(session.h, ms, ms, ms, ms);

    connection.h = WinHttpConnect(session.h, host.c_str(), parts.nPort, 0);
    if (!connection.h) return failed("Connecting");

    const DWORD flags = parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0;
    request.h = WinHttpOpenRequest(connection.h, method, path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                   WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
    if (!request.h) return failed("Creating the request");

    const std::wstring header = widen("Accept: " + accept);
    WinHttpAddRequestHeaders(request.h, header.c_str(), static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);
    for (const auto& line : headers) {
        const std::wstring extra = widen(line);
        WinHttpAddRequestHeaders(request.h, extra.c_str(), static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);
    }
    if (body && !contentType.empty()) {
        const std::wstring type = widen("Content-Type: " + contentType);
        WinHttpAddRequestHeaders(request.h, type.c_str(), static_cast<DWORD>(-1), WINHTTP_ADDREQ_FLAG_ADD);
    }
    const DWORD length = body ? static_cast<DWORD>(body->size()) : 0;
    if (!WinHttpSendRequest(request.h, WINHTTP_NO_ADDITIONAL_HEADERS, 0,
                            body ? const_cast<char*>(body->data()) : WINHTTP_NO_REQUEST_DATA, length, length, 0) ||
        !WinHttpReceiveResponse(request.h, nullptr))
        return failed("The request");

    DWORD status = 0, size = sizeof(status);
    if (!WinHttpQueryHeaders(request.h, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                             WINHTTP_HEADER_NAME_BY_INDEX, &status, &size, WINHTTP_NO_HEADER_INDEX))
        return failed("Reading the status");

    HttpResponse response;
    std::vector<char> buffer(64 * 1024);
    for (;;) {
        DWORD read = 0;
        if (!WinHttpReadData(request.h, buffer.data(), static_cast<DWORD>(buffer.size()), &read))
            return failed("Reading the response");
        if (read == 0) break;
        if (response.body.size() + read > kMaxBody) {
            HttpResponse tooBig;
            tooBig.error = "The response is too large";
            return tooBig;
        }
        response.body.append(buffer.data(), read);
    }
    response.status = static_cast<int>(status);
    return response;
}


HttpResponse httpGet(const std::string& url, const std::string& userAgent,
                     const std::string& accept, int timeoutSeconds,
                     const std::vector<std::string>& headers) {
    return performRequest(L"GET", url, nullptr, {}, userAgent, accept, timeoutSeconds, headers);
}

HttpResponse httpPost(const std::string& url, const std::string& body, const std::string& contentType,
                      const std::string& userAgent, const std::string& accept, int timeoutSeconds,
                      const std::vector<std::string>& headers) {
    return performRequest(L"POST", url, &body, contentType, userAgent, accept, timeoutSeconds, headers);
}

#else

static HttpResponse curlRequest(const std::string& url, const std::string* body, const std::string& contentType,
                                const std::string& userAgent, const std::string& accept, int timeoutSeconds,
                                const std::vector<std::string>& headers) {
    HttpResponse response;
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
        response.error = "Not an http(s) URL";
        return response;
    }

    // Arguments are passed to curl as they are: no shell is involved.
    const std::string timeout = std::to_string(timeoutSeconds);
    const std::string header = "Accept: " + accept;
    std::vector<const char*> argv = {"curl", "-sS", "-L", "--max-time", timeout.c_str(),
                                     "-A", userAgent.c_str(), "-H", header.c_str()};
    for (const auto& line : headers) {
        argv.push_back("-H");
        argv.push_back(line.c_str());
    }
    const std::string typeHeader = "Content-Type: " + contentType;
    if (body) {
        argv.insert(argv.end(), {"-X", "POST", "-H", typeHeader.c_str(), "--data-binary", body->c_str()});
    }
    argv.insert(argv.end(), {"-w", "\n%{http_code}", "--", url.c_str(), nullptr});

    int fds[2];
    if (pipe(fds) != 0) {
        response.error = "Could not create a pipe";
        return response;
    }
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_adddup2(&actions, fds[1], STDOUT_FILENO);
    posix_spawn_file_actions_addclose(&actions, fds[0]);
    posix_spawn_file_actions_addclose(&actions, fds[1]);
    pid_t child = 0;
    const int spawned = posix_spawnp(&child, "curl", &actions, nullptr,
                                     const_cast<char* const*>(argv.data()), environ);
    posix_spawn_file_actions_destroy(&actions);
    close(fds[1]);
    if (spawned != 0) {
        close(fds[0]);
        response.error = "Could not run curl";
        return response;
    }

    std::string output;
    char buffer[16 * 1024];
    ssize_t count = 0;
    while ((count = read(fds[0], buffer, sizeof(buffer))) > 0 && output.size() <= kMaxBody)
        output.append(buffer, static_cast<std::size_t>(count));
    close(fds[0]);
    int exitStatus = 0;
    waitpid(child, &exitStatus, 0);

    const std::size_t newline = output.rfind('\n');
    if (!WIFEXITED(exitStatus) || WEXITSTATUS(exitStatus) != 0 || newline == std::string::npos ||
        output.size() > kMaxBody) {
        response.error = "The request failed";
        return response;
    }
    response.status = std::atoi(output.c_str() + newline + 1);
    response.body = output.substr(0, newline);
    return response;
}

HttpResponse httpGet(const std::string& url, const std::string& userAgent,
                     const std::string& accept, int timeoutSeconds,
                     const std::vector<std::string>& headers) {
    return curlRequest(url, nullptr, {}, userAgent, accept, timeoutSeconds, headers);
}

HttpResponse httpPost(const std::string& url, const std::string& body, const std::string& contentType,
                      const std::string& userAgent, const std::string& accept, int timeoutSeconds,
                      const std::vector<std::string>& headers) {
    return curlRequest(url, &body, contentType, userAgent, accept, timeoutSeconds, headers);
}

#endif

} // namespace service
} // namespace space

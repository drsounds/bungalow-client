#pragma once

#include <string>

namespace space {
namespace service {

struct HttpResponse {
    int         status = 0;  // 0 when no response was received
    std::string body;
    std::string error;       // why there is no response
};

/// Blocking GET of an http(s) URL, following redirects, for use on worker
/// threads. Uses WinHTTP on Windows and the system's curl elsewhere.
HttpResponse httpGet(const std::string& url, const std::string& userAgent,
                     const std::string& accept, int timeoutSeconds = 15);

} // namespace service
} // namespace space

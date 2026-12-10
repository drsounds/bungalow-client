#pragma once

#include <string>
#include <vector>

namespace space {
namespace service {

struct HttpResponse {
    int         status = 0;  // 0 when no response was received
    std::string body;
    std::string error;       // why there is no response
};

/// Blocking GET of an http(s) URL, following redirects, for use on worker
/// threads. Uses WinHTTP on Windows and the system's curl elsewhere. headers
/// are further request headers, each a whole "Name: value" line.
HttpResponse httpGet(const std::string& url, const std::string& userAgent,
                     const std::string& accept, int timeoutSeconds = 15,
                     const std::vector<std::string>& headers = {});

/// Blocking POST of @p body, with the same behaviour as httpGet(). The body is
/// sent as @p contentType; the response's Accept is @p accept.
HttpResponse httpPost(const std::string& url, const std::string& body, const std::string& contentType,
                      const std::string& userAgent, const std::string& accept, int timeoutSeconds = 15,
                      const std::vector<std::string>& headers = {});

} // namespace service
} // namespace space

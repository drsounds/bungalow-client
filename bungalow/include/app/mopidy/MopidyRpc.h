#pragma once

#include "service/HttpClient.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <stdexcept>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace mopidy {

/// Where Mopidy's HTTP extension listens by default. From Windows the server
/// inside WSL answers on localhost.
inline const std::string kDefaultEndpoint = "http://127.0.0.1:6680/mopidy/rpc";

/// A track as Mopidy describes it.
struct Track {
    std::string uri;
    std::string title;
    std::string artist; ///< the artists, "A, B"
    std::string album;
    int lengthMs = 0;   ///< 0 when unknown
};

/// Mopidy can't be reached at all: it isn't running, or nothing listens there.
class UnreachableError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Mopidy answered, with an error.
class RpcError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

/// Blocking POST of a JSON body to the endpoint.
using Transport = std::function<service::HttpResponse(const std::string& url, const std::string& body)>;

/// A Transport over service::httpPost().
Transport httpTransport();

/// Calls Mopidy's core API over JSON-RPC (https://docs.mopidy.com/stable/api/http/).
/// Every call blocks. Safe to call from several threads.
class MopidyRpc {
public:
    /// @p endpoint is read on every call, so a setting change applies at once.
    explicit MopidyRpc(std::function<std::string()> endpoint = {}, Transport transport = {});

    /// The result of the core method (e.g. "core.playback.get_state"); @p params
    /// is a JSON object of named arguments, or null for none. Throws
    /// UnreachableError or RpcError.
    nlohmann::json call(const std::string& method, nlohmann::json params = nullptr) const;

private:
    std::function<std::string()> m_endpoint;
    Transport m_transport;
};

/// The tracks of a core.library.search result, in order.
std::vector<Track> parseSearchResult(const nlohmann::json& result);
/// The tracks of a core.tracklist.add result.
std::vector<Track> parseTlTracks(const nlohmann::json& result);
/// The tlid of the first entry of a core.tracklist.add result, or -1.
long long firstTlid(const nlohmann::json& result);

} // namespace mopidy
} // namespace app
} // namespace space

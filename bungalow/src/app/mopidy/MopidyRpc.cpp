#include "app/mopidy/MopidyRpc.h"

#include <atomic>
#include <utility>

namespace space {
namespace app {
namespace mopidy {
namespace {

std::string stringOf(const nlohmann::json& object, const char* key) {
    if (!object.is_object()) return {};
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
}

Track trackOf(const nlohmann::json& json) {
    Track track;
    track.uri = stringOf(json, "uri");
    track.title = stringOf(json, "name");
    if (json.contains("artists") && json.at("artists").is_array()) {
        for (const auto& artist : json.at("artists")) {
            const std::string name = stringOf(artist, "name");
            if (name.empty()) continue;
            if (!track.artist.empty()) track.artist += ", ";
            track.artist += name;
        }
    }
    if (json.contains("album")) track.album = stringOf(json.at("album"), "name");
    if (json.contains("length") && json.at("length").is_number())
        track.lengthMs = json.at("length").get<int>();
    return track;
}

} // namespace

Transport httpTransport() {
    return [](const std::string& url, const std::string& body) {
        return service::httpPost(url, body, "application/json", "Bungalow", "application/json", 10);
    };
}

MopidyRpc::MopidyRpc(std::function<std::string()> endpoint, Transport transport)
    : m_endpoint(std::move(endpoint)), m_transport(std::move(transport)) {
    if (!m_endpoint) m_endpoint = [] { return kDefaultEndpoint; };
    if (!m_transport) m_transport = httpTransport();
}

nlohmann::json MopidyRpc::call(const std::string& method, nlohmann::json params) const {
    static std::atomic<int> nextId{1};
    nlohmann::json request = {{"jsonrpc", "2.0"}, {"id", nextId++}, {"method", method}};
    if (!params.is_null()) request["params"] = std::move(params);

    const service::HttpResponse response = m_transport(m_endpoint(), request.dump());
    if (response.status == 0)
        throw UnreachableError("Mopidy is not reachable" +
                               (response.error.empty() ? std::string() : " (" + response.error + ")"));

    nlohmann::json body = nlohmann::json::parse(response.body, nullptr, false);
    if (!body.is_object())
        throw RpcError("Mopidy answered with something unexpected (HTTP " + std::to_string(response.status) + ")");
    if (body.contains("error") && body.at("error").is_object()) {
        const std::string message = stringOf(body.at("error"), "message");
        throw RpcError(method + ": " + (message.empty() ? "Mopidy reported an error" : message));
    }
    if (!body.contains("result"))
        throw RpcError(method + ": Mopidy gave no result");
    return body.at("result");
}

std::vector<Track> parseSearchResult(const nlohmann::json& result) {
    std::vector<Track> tracks;
    if (!result.is_array()) return tracks;
    for (const auto& backend : result) {
        if (!backend.is_object() || !backend.contains("tracks") || !backend.at("tracks").is_array()) continue;
        for (const auto& json : backend.at("tracks")) {
            Track track = trackOf(json);
            if (!track.uri.empty()) tracks.push_back(std::move(track));
        }
    }
    return tracks;
}

std::vector<Track> parseTlTracks(const nlohmann::json& result) {
    std::vector<Track> tracks;
    if (!result.is_array()) return tracks;
    for (const auto& entry : result)
        if (entry.is_object() && entry.contains("track")) tracks.push_back(trackOf(entry.at("track")));
    return tracks;
}

long long firstTlid(const nlohmann::json& result) {
    if (result.is_array() && !result.empty() && result.front().is_object()) {
        const auto found = result.front().find("tlid");
        if (found != result.front().end() && found->is_number_integer()) return found->get<long long>();
    }
    return -1;
}

} // namespace mopidy
} // namespace app
} // namespace space

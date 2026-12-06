#include "app/youtube/YouTubeSearch.h"

#include "app/catalogue/CatalogueUri.h"

#include <nlohmann/json.hpp>

#include <cctype>
#include <stdexcept>
#include <unordered_set>
#include <utility>

namespace space {
namespace app {
namespace youtube {
namespace {

using json = nlohmann::json;
using catalogue::urlEncode;

// A desktop browser, so we get the normal results page with ytInitialData.
const char* const kUserAgent =
    "Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) "
    "Chrome/124.0.0.0 Safari/537.36";

// The JSON object opening at text[start], or "" when it isn't closed.
std::string objectAt(const std::string& text, std::size_t start) {
    int depth = 0;
    bool inString = false;
    for (std::size_t i = start; i < text.size(); ++i) {
        const char c = text[i];
        if (inString) {
            if (c == '\\') ++i;
            else if (c == '"') inString = false;
        } else if (c == '"') {
            inString = true;
        } else if (c == '{') {
            ++depth;
        } else if (c == '}') {
            if (--depth == 0) return text.substr(start, i - start + 1);
        }
    }
    return {};
}

std::string text(const json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
}

// A renderer's text: either {"simpleText": ...} or {"runs": [{"text": ...}]}.
std::string rendererText(const json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_object()) return {};
    std::string result = text(*found, "simpleText");
    const auto runs = found->find("runs");
    if (result.empty() && runs != found->end() && runs->is_array())
        for (const auto& run : *runs)
            if (run.is_object()) result += text(run, "text");
    return result;
}

// The member object[key], or an empty object.
json member(const json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_object() ? *found : json::object();
}

// The newer layout's item: playlists and channels use it too.
Video lockupVideo(const json& lockup) {
    if (text(lockup, "contentType") != "LOCKUP_CONTENT_TYPE_VIDEO") return {};
    const json title = member(member(member(lockup, "metadata"), "lockupMetadataViewModel"), "title");
    return {text(lockup, "contentId"), text(title, "content")};
}

// The Data API escapes titles for HTML.
std::string htmlDecode(std::string value) {
    static const std::pair<const char*, const char*> kEntities[] = {
        {"&quot;", "\""}, {"&#39;", "'"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&amp;", "&"}};
    for (const auto& [entity, plain] : kEntities) {
        const std::string from = entity;
        for (auto at = value.find(from); at != std::string::npos; at = value.find(from, at + 1))
            value.replace(at, from.size(), plain);
    }
    return value;
}

} // namespace

Transport httpTransport() {
    return [](const std::string& url, const std::vector<std::string>& headers) {
        return service::httpGet(url, kUserAgent, "text/html,application/json", 15, headers);
    };
}

bool isVideoId(const std::string& value) {
    if (value.size() != 11) return false;
    for (char c : value)
        if (!std::isalnum(static_cast<unsigned char>(c)) && c != '-' && c != '_') return false;
    return true;
}

std::string videoUrl(const std::string& id) {
    return "https://www.youtube.com/watch?v=" + id;
}

std::string videoIdFromUrl(const std::string& text) {
    // Scheme and host, then what is after them.
    std::string rest = text;
    for (const char* scheme : {"https://", "http://"})
        if (rest.rfind(scheme, 0) == 0) { rest = rest.substr(std::string(scheme).size()); break; }
    const auto slash = rest.find('/');
    if (slash == std::string::npos) return {};
    std::string host = rest.substr(0, slash);
    for (char& ch : host) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
    const std::string path = rest.substr(slash);

    // The id runs to the next character that cannot be part of one.
    const auto idAt = [](const std::string& value, std::size_t from) -> std::string {
        const std::string id = value.substr(from, 11);
        if (!isVideoId(id)) return {};
        const std::size_t end = from + 11;
        if (end < value.size() && (std::isalnum(static_cast<unsigned char>(value[end])) || value[end] == '_' || value[end] == '-'))
            return {};
        return id;
    };
    if (host == "youtu.be" || host == "www.youtu.be")
        return idAt(path, 1);
    if (host != "youtube.com" && host != "www.youtube.com" && host != "m.youtube.com" &&
        host != "music.youtube.com")
        return {};
    for (const char* prefix : {"/shorts/", "/embed/", "/live/"})
        if (path.rfind(prefix, 0) == 0) return idAt(path, std::string(prefix).size());
    if (path.rfind("/watch", 0) != 0) return {};
    for (const char* key : {"?v=", "&v="}) {
        const auto at = path.find(key);
        if (at != std::string::npos) return idAt(path, at + 3);
    }
    return {};
}

std::vector<Video> parseResultsPage(const std::string& html) {
    static const std::string kRenderer = "\"videoRenderer\":";
    static const std::string kLockup = "\"lockupViewModel\":";
    std::vector<Video> videos;
    std::unordered_set<std::string> seen;
    auto renderer = html.find(kRenderer);
    auto lockup = html.find(kLockup);
    // Both layouts, in page order (npos is the largest position).
    while ((renderer != std::string::npos || lockup != std::string::npos) && videos.size() < kMaxVideos) {
        const bool isLockup = lockup < renderer;
        const std::string& marker = isLockup ? kLockup : kRenderer;
        auto& at = isLockup ? lockup : renderer;
        const std::size_t start = at + marker.size();
        at = html.find(marker, start);
        if (start >= html.size() || html[start] != '{') continue;
        const json object = json::parse(objectAt(html, start), nullptr, false);
        if (!object.is_object()) continue;
        Video video = isLockup ? lockupVideo(object)
                               : Video{text(object, "videoId"), rendererText(object, "title")};
        if (!isVideoId(video.id) || !seen.insert(video.id).second) continue;
        if (video.title.empty()) video.title = video.id;
        videos.push_back(std::move(video));
    }
    return videos;
}

std::vector<Video> parseApiResponse(const std::string& body) {
    std::vector<Video> videos;
    const json root = json::parse(body, nullptr, false);
    if (!root.is_object()) return videos;
    const auto items = root.find("items");
    if (items == root.end() || !items->is_array()) return videos;
    for (const auto& item : *items) {
        if (videos.size() >= kMaxVideos) break;
        if (!item.is_object()) continue;
        const auto id = item.find("id");
        if (id == item.end() || !id->is_object()) continue;
        Video video{text(*id, "videoId"), {}};
        if (!isVideoId(video.id)) continue;
        const auto snippet = item.find("snippet");
        if (snippet != item.end() && snippet->is_object()) video.title = htmlDecode(text(*snippet, "title"));
        if (video.title.empty()) video.title = video.id;
        videos.push_back(std::move(video));
    }
    return videos;
}

std::vector<Video> search(const std::string& query, const std::string& apiKey, const Transport& transport) {
    if (query.find_first_not_of(" \t\r\n") == std::string::npos) return {};

    if (!apiKey.empty()) {
        const auto response = transport(
            "https://www.googleapis.com/youtube/v3/search?part=snippet&type=video&videoEmbeddable=true"
            "&maxResults=" + std::to_string(kMaxVideos) + "&q=" + urlEncode(query) + "&key=" + urlEncode(apiKey),
            {});
        if (response.status == 200) {
            auto videos = parseApiResponse(response.body);
            if (!videos.empty()) return videos;
        }
    }

    // The consent cookies keep YouTube from answering with a consent page.
    const auto response = transport("https://www.youtube.com/results?hl=en&gl=US&search_query=" + urlEncode(query),
                                    {"Accept-Language: en-US,en;q=0.9", "Cookie: CONSENT=YES+1; SOCS=CAI"});
    if (response.status == 0) throw std::runtime_error("YouTube can't be reached: " + response.error);
    if (response.status != 200)
        throw std::runtime_error("YouTube answered with status " + std::to_string(response.status));
    return parseResultsPage(response.body);
}

} // namespace youtube
} // namespace app
} // namespace space

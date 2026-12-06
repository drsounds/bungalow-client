#pragma once

#include "service/HttpClient.h"

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace youtube {

/// One video found by a search.
struct Video {
    std::string id;
    std::string title;
};

/// Blocking GET; headers are whole "Name: value" lines.
using Transport = std::function<service::HttpResponse(const std::string& url,
                                                      const std::vector<std::string>& headers)>;

/// A Transport over service::httpGet(), posing as a desktop browser.
Transport httpTransport();

constexpr std::size_t kMaxVideos = 12;

/// Whether @p text is a bare 11-character YouTube video id.
bool isVideoId(const std::string& text);

/// The regular link to a video, https://www.youtube.com/watch?v=<id>: what a
/// video is dragged, copied and stored as in a playlist.
std::string videoUrl(const std::string& id);

/// The video id of a YouTube link (watch?v=, youtu.be/, /shorts/, /embed/, on
/// youtube.com, music.youtube.com or m.youtube.com), or "" for any other text.
std::string videoIdFromUrl(const std::string& text);

/// The videos in the ytInitialData of a youtube.com/results page, in order.
/// YouTube serves two layouts of it; both are read.
std::vector<Video> parseResultsPage(const std::string& html);

/// The videos of a YouTube Data API v3 search response.
std::vector<Video> parseApiResponse(const std::string& body);

/// The top videos for @p query: through the Data API when @p apiKey is set,
/// otherwise, or when the API gives nothing (bad key, quota), by reading the
/// public results page. Blocks. Throws std::runtime_error when YouTube can't
/// be asked.
std::vector<Video> search(const std::string& query, const std::string& apiKey, const Transport& transport);

} // namespace youtube
} // namespace app
} // namespace space

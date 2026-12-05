#include "app/musicbrainz/MusicBrainzService.h"

#include "app/catalogue/CatalogueUri.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <stdexcept>
#include <thread>

namespace space {
namespace app {
namespace musicbrainz {
namespace {

using json = nlohmann::json;
using catalogue::urlEncode;

const std::string kBase = "https://musicbrainz.org/ws/2/";
constexpr int kSearchLimit = 25;
// MusicBrainz's largest page.
constexpr int kMaxLimit = 100;
// Further attempts at a request answered with 503, each spaced like any other.
constexpr int kRetries = 2;

bool isBlank(const std::string& value) {
    return value.find_first_not_of(" \t\r\n") == std::string::npos;
}

std::string text(const json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_string() ? found->get<std::string>() : std::string();
}

std::string firstText(const json& object, const char* key) {
    const auto found = object.find(key);
    if (found == object.end() || !found->is_array() || found->empty() || !found->front().is_string())
        return {};
    return found->front().get<std::string>();
}

// The objects of the array at @p key.
std::vector<json> objects(const json& object, const char* key) {
    std::vector<json> result;
    const auto found = object.find(key);
    if (found == object.end() || !found->is_array()) return result;
    for (const auto& item : *found)
        if (item.is_object()) result.push_back(item);
    return result;
}

// An artist-credit array as one display string ("A feat. B").
std::string creditText(const json& object) {
    std::string result;
    for (const auto& credit : objects(object, "artist-credit"))
        result += text(credit, "name") + text(credit, "joinphrase");
    return result;
}

service::MusicCatalogueService::Artist toArtist(const json& object) {
    service::MusicCatalogueService::Artist artist;
    artist.id = text(object, "id");
    artist.name = text(object, "name");
    artist.isni = firstText(object, "isnis");
    return artist;
}

service::MusicCatalogueService::Release toRelease(const json& object) {
    service::MusicCatalogueService::Release release;
    release.id = text(object, "id");
    release.title = text(object, "title");
    release.releaseDate = text(object, "date");
    release.upc = text(object, "barcode");
    release.artist = creditText(object);
    return release;
}

service::MusicCatalogueService::Recording toRecording(const json& object) {
    service::MusicCatalogueService::Recording recording;
    recording.id = text(object, "id");
    recording.title = text(object, "title");
    recording.isrc = firstText(object, "isrcs");
    recording.artist = creditText(object);
    for (const auto& credit : objects(object, "artist-credit")) {
        const std::string name = text(credit, "name");
        if (!name.empty()) recording.artists.push_back(name);
    }
    const auto length = object.find("length");
    if (length != object.end() && length->is_number_integer()) recording.durationMs = length->get<int>();
    return recording;
}

// The entities of the array at @p key of the response @p body.
template <class Entity>
std::vector<Entity> parseList(const std::optional<std::string>& body, const char* key,
                              Entity (*convert)(const json&)) {
    std::vector<Entity> result;
    if (!body) return result;
    const json root = json::parse(*body, nullptr, false);
    if (!root.is_object()) throw std::runtime_error("MusicBrainz sent an unreadable answer");
    for (const auto& object : objects(root, key))
        result.push_back(convert(object));
    return result;
}

template <class Entity>
std::optional<Entity> first(std::vector<Entity> entities) {
    if (entities.empty()) return std::nullopt;
    return std::move(entities.front());
}

// An identifier without its separators, upper-cased; "" unless it has between
// @p shortest and @p longest letters and digits.
std::string identifier(const std::string& value, std::size_t shortest, std::size_t longest) {
    std::string result;
    for (char raw : value) {
        const auto c = static_cast<unsigned char>(raw);
        if (std::isalnum(c)) result += static_cast<char>(std::toupper(c));
        else if (c != ' ' && c != '-') return {};
    }
    return result.size() >= shortest && result.size() <= longest ? result : std::string();
}

std::string paging(int offset, int limit) {
    return "&limit=" + std::to_string(limit <= 0 ? kSearchLimit : std::min(limit, kMaxLimit)) +
           "&offset=" + std::to_string(std::max(0, offset));
}

std::string searchPath(const char* entity, const std::string& query, int limit = kSearchLimit) {
    return std::string(entity) + "?query=" + urlEncode(query) + "&limit=" + std::to_string(limit);
}

} // namespace

MusicBrainzService::MusicBrainzService(const std::string& contact, Transport transport,
                                       std::chrono::milliseconds minInterval)
    : m_transport(std::move(transport)), m_minInterval(minInterval) {
    if (!m_transport)
        m_transport = [](const std::string& url, const std::string& userAgent) {
            return service::httpGet(url, userAgent, "application/json");
        };
    setContact(contact);
}

void MusicBrainzService::setContact(const std::string& contact) {
    // It goes into a header, so line breaks and other controls are dropped.
    std::string clean;
    for (char c : contact)
        if (static_cast<unsigned char>(c) >= 32 && c != 127) clean += c;
    const std::lock_guard<std::mutex> lock(m_agentMutex);
    m_userAgent = "Bungalow/1.0.0";
    if (!isBlank(clean)) m_userAgent += " ( " + clean + " )";
}

std::optional<std::string> MusicBrainzService::get(const std::string& path) {
    const std::string url = kBase + path + (path.find('?') == std::string::npos ? "?" : "&") + "fmt=json";
    const auto ask = [&] {
        {
            // Held while waiting, so concurrent callers queue up behind each other.
            const std::lock_guard<std::mutex> lock(m_throttle);
            std::this_thread::sleep_until(m_nextRequest);
            m_nextRequest = std::chrono::steady_clock::now() + m_minInterval;
        }
        std::string userAgent;
        {
            const std::lock_guard<std::mutex> lock(m_agentMutex);
            userAgent = m_userAgent;
        }
        return m_transport(url, userAgent);
    };
    service::HttpResponse response = ask();
    // MusicBrainz sheds requests when it is loaded; trying again usually gets through.
    for (int retry = 0; retry < kRetries && response.status == 503; ++retry) response = ask();
    if (response.status == 200) return std::move(response.body);
    if (response.status == 400 || response.status == 404) return std::nullopt;
    if (response.status == 0) throw std::runtime_error("MusicBrainz can't be reached: " + response.error);
    if (response.status == 503) throw std::runtime_error("MusicBrainz is busy; try again shortly");
    throw std::runtime_error("MusicBrainz answered with status " + std::to_string(response.status));
}

// ── Search ───────────────────────────────────────────────────────────────────

std::vector<MusicBrainzService::Artist> MusicBrainzService::searchArtists(const std::string& query) {
    if (isBlank(query)) return {};
    return parseList(get(searchPath("artist", query)), "artists", &toArtist);
}

std::vector<MusicBrainzService::Release> MusicBrainzService::searchReleases(const std::string& query) {
    if (isBlank(query)) return {};
    return parseList(get(searchPath("release", query)), "releases", &toRelease);
}

std::vector<MusicBrainzService::Recording> MusicBrainzService::searchRecordings(const std::string& query) {
    if (isBlank(query)) return {};
    return parseList(get(searchPath("recording", query)), "recordings", &toRecording);
}

// ── Lookups ──────────────────────────────────────────────────────────────────

std::optional<MusicBrainzService::Artist> MusicBrainzService::getArtistByIsni(const std::string& isni) {
    const std::string code = identifier(isni, 16, 16);
    if (code.empty()) return std::nullopt;
    // There is no ISNI endpoint; searching the isni field resolves one.
    return first(parseList(get(searchPath("artist", "isni:" + code, 1)), "artists", &toArtist));
}

std::optional<MusicBrainzService::Release> MusicBrainzService::getReleaseByUpc(const std::string& upc) {
    const std::string code = identifier(upc, 8, 14);
    if (code.empty()) return std::nullopt;
    return first(parseList(get(searchPath("release", "barcode:" + code, 1)), "releases", &toRelease));
}

std::optional<MusicBrainzService::Recording> MusicBrainzService::getRecordingByIsrc(const std::string& isrc) {
    const std::string code = identifier(isrc, 12, 12);
    if (code.empty()) return std::nullopt;
    auto recording = first(parseList(get("isrc/" + code + "?inc=artist-credits"), "recordings", &toRecording));
    if (recording) recording->isrc = code; // the answer doesn't repeat it
    return recording;
}

// ── Browsing ─────────────────────────────────────────────────────────────────

std::vector<MusicBrainzService::Release> MusicBrainzService::browseReleasesByArtist(
    const std::string& artistId, int offset, int limit) {
    if (isBlank(artistId)) return {};
    // Browsing leaves out credits (and ISRCs) unless asked for them.
    return parseList(get("release?artist=" + urlEncode(artistId) + "&inc=artist-credits" +
                         paging(offset, limit)),
                     "releases", &toRelease);
}

std::vector<MusicBrainzService::Recording> MusicBrainzService::browseRecordingsByRelease(
    const std::string& releaseId, int offset, int limit) {
    if (isBlank(releaseId)) return {};
    return parseList(get("recording?release=" + urlEncode(releaseId) + "&inc=artist-credits+isrcs" +
                         paging(offset, limit)),
                     "recordings", &toRecording);
}

} // namespace musicbrainz
} // namespace app
} // namespace space

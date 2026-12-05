#include "app/catalogue/CatalogueUri.h"

namespace space {
namespace app {
namespace catalogue {
namespace {

const std::string kPrefix = "bungalow:catalog:";
// The largest page catalogues are asked for.
constexpr int kBrowseLimit = 100;

const char* kindName(Kind kind) {
    switch (kind) {
        case Kind::Artists:    return "artists";
        case Kind::Releases:   return "releases";
        case Kind::Recordings: return "recordings";
    }
    return "artists";
}

std::optional<Kind> kindNamed(const std::string& name) {
    for (Kind kind : {Kind::Artists, Kind::Releases, Kind::Recordings})
        if (name == kindName(kind)) return kind;
    return std::nullopt;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// A service id keeps its colons, but not what would end it.
std::string escapeId(const std::string& id) {
    std::string out;
    for (char c : id) {
        if (c == '%') out += "%25";
        else if (c == '?') out += "%3F";
        else if (c == '#') out += "%23";
        else if (c == '+') out += "%2B";
        else out += c;
    }
    return out;
}

} // namespace

std::string urlEncode(const std::string& text) {
    static const char* const kHex = "0123456789ABCDEF";
    std::string out;
    for (char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
            c == '-' || c == '.' || c == '_' || c == '~') {
            out += raw;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

std::string urlDecode(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '+') {
            out += ' ';
        } else if (text[i] == '%' && i + 2 < text.size() && hexValue(text[i + 1]) >= 0 &&
                   hexValue(text[i + 2]) >= 0) {
            out += static_cast<char>(hexValue(text[i + 1]) * 16 + hexValue(text[i + 2]));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

std::string CatalogueUri::toString() const {
    std::string uri = kPrefix + escapeId(serviceId) + ":" + kindName(kind);
    char separator = '?';
    const auto add = [&](const char* name, const std::string& value) {
        if (value.empty()) return;
        uri += separator;
        uri += name;
        uri += '=';
        uri += urlEncode(value);
        separator = '&';
    };
    add("q", query);
    add("artist", artist);
    add("release", release);
    return uri;
}

std::optional<CatalogueUri> CatalogueUri::parse(const std::string& uri) {
    if (uri.rfind(kPrefix, 0) != 0) return std::nullopt;
    const std::size_t question = uri.find('?');
    const std::string path = uri.substr(kPrefix.size(),
        question == std::string::npos ? std::string::npos : question - kPrefix.size());
    // The service id may itself hold colons; the kind is what follows the last.
    const std::size_t colon = path.rfind(':');
    if (colon == std::string::npos || colon == 0) return std::nullopt;
    const auto kind = kindNamed(path.substr(colon + 1));
    if (!kind) return std::nullopt;

    CatalogueUri result;
    result.serviceId = urlDecode(path.substr(0, colon));
    result.kind = *kind;
    std::size_t start = question == std::string::npos ? uri.size() : question + 1;
    while (start < uri.size()) {
        std::size_t end = uri.find('&', start);
        if (end == std::string::npos) end = uri.size();
        const std::string pair = uri.substr(start, end - start);
        const std::size_t equals = pair.find('=');
        if (equals != std::string::npos) {
            const std::string name = pair.substr(0, equals);
            const std::string value = urlDecode(pair.substr(equals + 1));
            if (name == "q") result.query = value;
            else if (name == "artist") result.artist = value;
            else if (name == "release") result.release = value;
        }
        start = end + 1;
    }
    return result;
}

CatalogueResults fetchPage(service::MusicCatalogueService& catalogue, const CatalogueUri& uri) {
    CatalogueResults results;
    const bool blank = uri.query.find_first_not_of(" \t") == std::string::npos;
    switch (uri.kind) {
        case Kind::Artists:
            if (!blank) results.artists = catalogue.searchArtists(uri.query);
            break;
        case Kind::Releases:
            if (!uri.artist.empty())
                results.releases = catalogue.browseReleasesByArtist(uri.artist, 0, kBrowseLimit);
            else if (!blank)
                results.releases = catalogue.searchReleases(uri.query);
            break;
        case Kind::Recordings:
            if (!uri.release.empty())
                results.recordings = catalogue.browseRecordingsByRelease(uri.release, 0, kBrowseLimit);
            else if (!blank)
                results.recordings = catalogue.searchRecordings(uri.query);
            break;
    }
    return results;
}

} // namespace catalogue
} // namespace app
} // namespace space

#include "playlist/MusikRef.h"

#include <cctype>

namespace space {
namespace playlist {

namespace {

std::string trim(const std::string& text) {
    const auto first = text.find_first_not_of(" \t\r\n");
    if (first == std::string::npos) return {};
    return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

} // namespace

std::string percentEncode(const std::string& text) {
    static const char* const kHex = "0123456789ABCDEF";
    std::string out;
    for (char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
            out += raw;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

std::string normalizeIsrc(const std::string& isrc) {
    std::string out;
    for (char c : isrc) {
        if (c == '-' || c == ' ' || c == '.') continue;
        out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    }
    return out;
}

bool isValidIsrc(const std::string& isrc) {
    if (isrc.size() != 12) return false;
    for (size_t i = 0; i < isrc.size(); ++i) {
        const auto c = static_cast<unsigned char>(isrc[i]);
        if (i < 2 ? !std::isupper(c) : i < 5 ? !(std::isupper(c) || std::isdigit(c)) : !std::isdigit(c))
            return false;
    }
    return true;
}

std::string musikReleaseRef(const std::string& artist, const std::string& release) {
    const std::string a = trim(artist), r = trim(release);
    if (a.empty() || r.empty()) return {};
    return "musik:artist:" + percentEncode(a) + ":release:" + percentEncode(r);
}

std::string musikArtistRef(const std::string& artist) {
    const std::string a = trim(artist);
    return a.empty() ? std::string() : "musik:artist:" + percentEncode(a);
}

std::string musikRef(const MusicMetadata& metadata) {
    const std::string isrc = normalizeIsrc(metadata.isrc);
    if (isValidIsrc(isrc)) return "musik:isrc:" + isrc;

    const std::string title = trim(metadata.title);
    if (title.empty()) return {};
    const std::string artist = trim(metadata.artist).empty() ? trim(metadata.albumArtist) : trim(metadata.artist);
    const std::string release = trim(metadata.release);
    const std::string version = trim(metadata.version);
    const bool numbered = metadata.trackNumber > 0 && metadata.trackNumber <= 99;

    // The name form needs both coordinates above the recording (§6).
    if (!artist.empty() && !release.empty()) {
        std::string ref = musikReleaseRef(artist, release);
        if (numbered) ref += ":track:" + std::to_string(metadata.trackNumber);
        ref += ":name:" + percentEncode(title);
        if (!version.empty()) ref += ":version:" + percentEncode(version);
        return ref;
    }
    // Otherwise the query form, which takes whatever is known (§7).
    std::string ref = "musik:track?name=" + percentEncode(title);
    if (!artist.empty()) ref += "&artist_name=" + percentEncode(artist);
    if (!release.empty()) {
        ref += "&release_name=" + percentEncode(release);
        if (numbered) ref += "&number=" + std::to_string(metadata.trackNumber);
    }
    if (!version.empty()) ref += "&version=" + percentEncode(version);
    return ref;
}

} // namespace playlist
} // namespace space

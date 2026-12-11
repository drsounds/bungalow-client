#include "SPContentPolicy.h"

#include <algorithm>
#include <cctype>
#include <mutex>
#include <utility>

namespace space {
namespace policy {

namespace {

struct Protocol {
    const char* scheme;
    const char* network;
};

// URI schemes of peer-to-peer file-sharing networks known for piracy.
const Protocol kPeerToPeerSchemes[] = {
    { "magnet",   "BitTorrent" },
    { "ed2k",     "eDonkey" },
    { "dchub",    "Direct Connect" },
    { "nmdc",     "Direct Connect" },
    { "nmdcs",    "Direct Connect" },
    { "adc",      "Direct Connect" },
    { "adcs",     "Direct Connect" },
    { "gnutella", "Gnutella" },
    { "gnet",     "Gnutella" },
    { "thunder",  "Thunder" },
    { "flashget", "FlashGet" },
    { "qqdl",     "QQ Download" },
    { "fs2you",   "FS2You" },
    { "sig2dat",  "Kazaa" },
};

// Fragments that give a link away wherever they sit in it.
const Protocol kPeerToPeerMarkers[] = {
    { "magnet:?",      "BitTorrent" },
    { "urn:btih:",     "BitTorrent" },  // BitTorrent v1 info hash
    { "urn:btmh:",     "BitTorrent" },  // BitTorrent v2 info hash
    { "x-bittorrent",  "BitTorrent" },  // its MIME type
    { "ed2k://",       "eDonkey" },
};

// Files that index content on a file-sharing network.
const Protocol kPeerToPeerFiles[] = {
    { ".torrent", "BitTorrent" },
    { ".nzb",     "Usenet NZB" },
};

// Schemes that move files rather than name works.
const char* const kFileTransferSchemes[] = {
    "ftp", "ftps", "sftp", "tftp", "scp", "smb", "cifs", "nfs", "afp", "dav", "davs", "webdav", "webdavs",
};

// Schemes whose URI carries the content itself.
const char* const kEmbeddingSchemes[] = { "data", "blob", "filesystem" };

// File-hosting ("one-click hosting") services.
const char* const kFileHosts[] = {
    "mega.nz", "mega.io", "mega.co.nz", "mediafire.com", "rapidgator.net", "rg.to", "uploaded.net", "ul.to",
    "nitroflare.com", "1fichier.com", "turbobit.net", "zippyshare.com", "katfile.com", "ddownload.com",
    "uptobox.com", "filefactory.com", "hitfile.net", "depositfiles.com", "sendspace.com", "anonfiles.com",
    "bayfiles.com", "krakenfiles.com", "pixeldrain.com", "gofile.io", "workupload.com",
};

// Audio, video and archive files: a link ending in one is a copy of a work.
const char* const kFileExtensions[] = {
    "mp3", "flac", "wav", "wave", "aif", "aiff", "aifc", "ogg", "oga", "opus", "m4a", "m4b", "m4p", "aac", "wma",
    "ape", "wv", "alac", "mka", "dsf", "dff", "mpc", "tta",
    "mp4", "m4v", "mkv", "avi", "mov", "webm", "wmv", "flv", "mpg", "mpeg",
    "zip", "rar", "7z", "tar", "gz", "tgz", "bz2", "xz", "iso", "dmg", "cue",
};

constexpr size_t kMaxEncodedRun = 160;

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

std::string percentDecode(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size()) {
            const int hi = hexValue(text[i + 1]), lo = hexValue(text[i + 2]);
            if (hi >= 0 && lo >= 0) {
                out += static_cast<char>(hi * 16 + lo);
                i += 2;
                continue;
            }
        }
        out += text[i];
    }
    return out;
}

bool isSchemeChar(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '+' || c == '-' || c == '.';
}

bool isControl(unsigned char c, bool allowBreaks) {
    if (allowBreaks && (c == '\t' || c == '\n' || c == '\r')) return false;
    return c < 0x20 || c == 0x7f;
}

bool startsWith(const std::string& text, const std::string& prefix) {
    return text.compare(0, prefix.size(), prefix) == 0;
}

bool endsWith(const std::string& text, const std::string& suffix) {
    return text.size() >= suffix.size() && text.compare(text.size() - suffix.size(), suffix.size(), suffix) == 0;
}

// `scheme:` at `at` begins a link when it does not continue a word or
// another scheme. A preceding ':' only counts for `scheme://`, so a base62
// token in a federated link is not taken for a scheme.
bool startsLink(const std::string& text, size_t at, const std::string& scheme) {
    const size_t after = at + scheme.size() + 1;
    if (after >= text.size() || std::isspace(static_cast<unsigned char>(text[after]))) return false;
    if (at == 0) return true;
    const char before = text[at - 1];
    if (before == ':') return text.compare(after, 2, "//") == 0;
    return !isSchemeChar(before);
}

std::string findIn(const std::string& t) {
    for (const auto& marker : kPeerToPeerMarkers)
        if (t.find(marker.scheme) != std::string::npos) return marker.network;
    for (const auto& protocol : kPeerToPeerSchemes) {
        const std::string scheme = protocol.scheme;
        for (size_t at = t.find(scheme + ":"); at != std::string::npos; at = t.find(scheme + ":", at + 1))
            if (startsLink(t, at, scheme)) return protocol.network;
    }
    // A file name with the extension: preceded by a name, not followed by more of a word.
    for (const auto& file : kPeerToPeerFiles) {
        const std::string extension = file.scheme;
        for (size_t at = t.find(extension); at != std::string::npos; at = t.find(extension, at + 1)) {
            const size_t end = at + extension.size();
            const bool named = at > 0 && (std::isalnum(static_cast<unsigned char>(t[at - 1])) ||
                                          t[at - 1] == '_' || t[at - 1] == '-' || t[at - 1] == ')' ||
                                          t[at - 1] == ']');
            const bool ends = end == t.size() || !std::isalnum(static_cast<unsigned char>(t[end]));
            if (named && ends) return file.network;
        }
    }
    return {};
}

// The scheme of `uri`, lower case; empty when it has none. A single letter
// is a drive (C:\…), not a scheme.
std::string schemeOf(const std::string& uri) {
    const size_t colon = uri.find(':');
    if (colon == std::string::npos || colon < 2) return {};
    for (size_t i = 0; i < colon; ++i) {
        const char c = uri[i];
        if (i == 0 ? !std::isalpha(static_cast<unsigned char>(c)) : !isSchemeChar(c)) return {};
    }
    return lower(uri.substr(0, colon));
}

bool isLocalPath(const std::string& uri) {
    if (uri.empty()) return false;
    if (uri[0] == '/' || uri[0] == '\\' || uri[0] == '~') return true;
    return uri.size() >= 3 && std::isalpha(static_cast<unsigned char>(uri[0])) && uri[1] == ':' &&
           (uri[2] == '\\' || uri[2] == '/');
}

// "https://user@www.Host.com:443/path?q#f" → host "host.com", path "/path".
void splitWebUri(const std::string& uri, std::string& host, std::string& path) {
    const size_t start = uri.find("//");
    if (start == std::string::npos) return;
    const size_t hostStart = start + 2;
    const size_t hostEnd = std::min(uri.find_first_of("/?#", hostStart), uri.size());
    host = lower(uri.substr(hostStart, hostEnd - hostStart));
    const size_t at = host.rfind('@');
    if (at != std::string::npos) host.erase(0, at + 1);
    const size_t port = host.find(':');
    if (port != std::string::npos) host.resize(port);
    if (startsWith(host, "www.")) host.erase(0, 4);
    if (hostEnd < uri.size() && uri[hostEnd] == '/') {
        const size_t pathEnd = std::min(uri.find_first_of("?#", hostEnd), uri.size());
        path = lower(percentDecode(uri.substr(hostEnd, pathEnd - hostEnd)));
    }
}

std::string peerToPeerReason(const std::string& network) {
    return network + " links are blocked: Bungalow doesn't open, add or share links to peer-to-peer file sharing.";
}

std::mutex& reporterMutex() {
    static std::mutex mutex;
    return mutex;
}

std::function<void(const std::string&)>& reporterSlot() {
    static std::function<void(const std::string&)> reporter;
    return reporter;
}

} // namespace

std::string findPeerToPeerLink(const std::string& text) {
    // Look at the text as given and percent-decoded, up to three times over.
    std::string t = lower(text);
    for (int round = 0; round < 4; ++round) {
        if (const std::string network = findIn(t); !network.empty()) return network;
        std::string decoded = lower(percentDecode(t));
        if (decoded == t) break;
        t = std::move(decoded);
    }
    return {};
}

Verdict checkIncoming(const std::string& text) {
    const std::string network = findPeerToPeerLink(text);
    if (!network.empty()) return { peerToPeerReason(network) };
    return {};
}

Verdict checkShareableUri(const std::string& uri) {
    static const std::string kNotFiles = "playlists hold links to music and its details, not files.";
    if (uri.empty()) return { "An empty link can't be shared." };
    if (uri.size() > kMaxUriLength) return { "This link is too long to share: " + kNotFiles };
    for (char c : uri)
        if (isControl(static_cast<unsigned char>(c), false)) return { "This link contains control characters." };
    if (Verdict incoming = checkIncoming(uri); !incoming) return incoming;
    if (isLocalPath(uri)) return { "Files on your computer can't be shared: " + kNotFiles };

    const std::string scheme = schemeOf(uri);
    if (scheme.empty()) return { "\"" + uri + "\" isn't a link: " + kNotFiles };
    if (scheme == "file") return { "Files on your computer can't be shared: " + kNotFiles };
    for (const char* embedding : kEmbeddingSchemes)
        if (scheme == embedding) return { "Links with content inside them can't be shared: " + kNotFiles };
    for (const char* transfer : kFileTransferSchemes)
        if (scheme == transfer) return { "File-transfer links can't be shared: " + kNotFiles };

    if (scheme == "http" || scheme == "https") {
        std::string host, path;
        splitWebUri(uri, host, path);
        for (const char* fileHost : kFileHosts)
            if (host == fileHost || endsWith(host, std::string(".") + fileHost))
                return { "Links to file-hosting services can't be shared: " + kNotFiles };
        const size_t dot = path.rfind('.');
        if (dot != std::string::npos && path.find('/', dot) == std::string::npos) {
            const std::string extension = path.substr(dot + 1);
            for (const char* file : kFileExtensions)
                if (extension == file)
                    return { "Direct links to audio, video or archive files can't be shared: " + kNotFiles };
        }
    }
    return {};
}

Verdict checkMetadata(const std::string& text, size_t maxLength, const std::string& what) {
    if (text.size() > maxLength)
        return { what + " is too long to share (at most " + std::to_string(maxLength) + " characters)." };
    size_t run = 0;
    for (char ch : text) {
        const auto c = static_cast<unsigned char>(ch);
        if (isControl(c, true)) return { what + " contains control characters." };
        // Base64, base64url and hex all stay within these.
        const bool encoded = std::isalnum(c) || c == '+' || c == '/' || c == '=' || c == '_' || c == '-';
        run = encoded ? run + 1 : 0;
        if (run >= kMaxEncodedRun)
            return { what + " looks like encoded data: shared playlists hold details about music, not files." };
    }
    const std::string network = findPeerToPeerLink(text);
    if (!network.empty())
        return { what + " contains a " + network +
                 " link, and links to peer-to-peer file sharing are blocked in Bungalow." };
    return {};
}

std::vector<std::string> filterIncoming(const std::vector<std::string>& uris) {
    std::vector<std::string> kept;
    std::string blocked;
    for (const auto& uri : uris) {
        Verdict verdict = checkIncoming(uri);
        if (verdict) kept.push_back(uri);
        else if (blocked.empty()) blocked = std::move(verdict.reason);
    }
    if (!blocked.empty()) report(blocked);
    return kept;
}

void setReporter(std::function<void(const std::string&)> reporter) {
    std::lock_guard<std::mutex> lock(reporterMutex());
    reporterSlot() = std::move(reporter);
}

void report(const std::string& message) {
    std::function<void(const std::string&)> reporter;
    {
        std::lock_guard<std::mutex> lock(reporterMutex());
        reporter = reporterSlot();
    }
    if (reporter) reporter(message);
}

} // namespace policy
} // namespace space

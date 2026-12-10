#include "playlist/git/GitPlaylistUri.h"

#include "playlist/Upsl.h"

#include <algorithm>
#include <cctype>

namespace space {
namespace playlist {
namespace {

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool isDrivePath(const std::string& text) {
    return text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':' &&
           (text.size() == 2 || text[2] == '\\' || text[2] == '/');
}

std::string stripGit(std::string path) {
    while (!path.empty() && (path.back() == '/' || path.back() == '\\')) path.pop_back();
    if (path.size() > 4 && lower(path.substr(path.size() - 4)) == ".git") path.resize(path.size() - 4);
    return path;
}

} // namespace

std::optional<GitRemote> GitRemote::parse(const std::string& url) {
    if (url.empty() || url.find_first_of("\r\n") != std::string::npos) return std::nullopt;
    GitRemote remote;
    remote.url = url;

    // Radicle: rad://<RID>[/<NID>], or the RID as rad prints it, rad:<RID>.
    // Both are base58, so their case is kept.
    if (url.rfind("rad:", 0) == 0) {
        std::string rest = url.substr(url.rfind("rad://", 0) == 0 ? 6 : 4);
        while (!rest.empty() && rest.back() == '/') rest.pop_back();
        const size_t slash = rest.find('/');
        remote.scheme = "rad";
        remote.host = rest.substr(0, slash);
        remote.path = slash == std::string::npos ? std::string() : rest.substr(slash + 1);
        if (remote.host.size() < 2 || remote.host[0] != 'z' || remote.path.find('/') != std::string::npos ||
            remote.host.find_first_of(":@ \t") != std::string::npos)
            return std::nullopt;
        remote.url = "rad://" + remote.host + (remote.path.empty() ? "" : "/" + remote.path);
        return remote;
    }

    const size_t schemeEnd = url.find("://");
    if (schemeEnd != std::string::npos) {
        remote.scheme = lower(url.substr(0, schemeEnd));
        std::string rest = url.substr(schemeEnd + 3);
        if (remote.scheme == "file") {
            // file:///C:/x -> C:/x, file:///srv/x -> /srv/x
            if (rest.size() > 3 && rest[0] == '/' && isDrivePath(rest.substr(1))) rest.erase(0, 1);
            if (rest.empty()) return std::nullopt;
            remote.path = rest;
            return remote;
        }
        if (remote.scheme != "https" && remote.scheme != "http" && remote.scheme != "ssh" && remote.scheme != "git")
            return std::nullopt;
        const size_t slash = rest.find('/');
        std::string authority = rest.substr(0, slash);
        remote.path = slash == std::string::npos ? std::string() : rest.substr(slash + 1);
        const size_t at = authority.rfind('@');
        if (at != std::string::npos) {
            remote.user = authority.substr(0, at);
            // Never keep a password that came in the URL.
            const size_t colon = remote.user.find(':');
            if (colon != std::string::npos) remote.user.resize(colon);
            authority = authority.substr(at + 1);
        }
        const size_t colon = authority.rfind(':');
        if (colon != std::string::npos && authority.find(']') == std::string::npos) {
            remote.port = authority.substr(colon + 1);
            authority.resize(colon);
        }
        remote.host = lower(authority);
        if (remote.host.empty() || remote.path.empty()) return std::nullopt;
        return remote;
    }

    // [user@]host:path, as long as it isn't a Windows drive.
    const size_t colon = url.find(':');
    const size_t firstSlash = url.find_first_of("/\\");
    if (colon != std::string::npos && !isDrivePath(url) && (firstSlash == std::string::npos || colon < firstSlash)) {
        remote.scheme = "ssh";
        remote.scpLike = true;
        std::string authority = url.substr(0, colon);
        remote.path = url.substr(colon + 1);
        const size_t at = authority.rfind('@');
        if (at != std::string::npos) {
            remote.user = authority.substr(0, at);
            authority = authority.substr(at + 1);
        }
        remote.host = lower(authority);
        while (!remote.path.empty() && remote.path.front() == '/') remote.path.erase(0, 1);
        if (remote.host.empty() || remote.path.empty()) return std::nullopt;
        return remote;
    }

    // A local path.
    remote.scheme = "file";
    remote.path = url;
    return remote;
}

std::string GitRemote::owner() const {
    if (isLocal()) return {};
    const size_t slash = path.find('/');
    return slash == std::string::npos ? std::string() : path.substr(0, slash);
}

std::string GitRemote::name() const {
    const std::string trimmed = stripGit(path);
    const size_t slash = trimmed.find_last_of("/\\");
    return slash == std::string::npos ? trimmed : trimmed.substr(slash + 1);
}

std::string GitRemote::sibling(const std::string& siblingName) const {
    std::string trimmed = url;
    while (!trimmed.empty() && (trimmed.back() == '/' || trimmed.back() == '\\')) trimmed.pop_back();
    const size_t slash = trimmed.find_last_of(scpLike ? "/:" : "/\\");
    if (slash == std::string::npos) return siblingName + ".git";
    const bool keepGit = trimmed.size() > 4 && lower(trimmed.substr(trimmed.size() - 4)) == ".git";
    return trimmed.substr(0, slash + 1) + siblingName + (keepGit || !isLocal() ? ".git" : "");
}

std::string GitRemote::key() const {
    if (isLocal()) {
        std::string normalized = stripGit(path);
        std::replace(normalized.begin(), normalized.end(), '\\', '/');
        return "file:" + lower(normalized);
    }
    return scheme + "://" + host + (port.empty() ? "" : ":" + port) + "/" + stripGit(path);
}

std::string joinGitBase(const std::string& base, const std::string& name) {
    std::string trimmed = base;
    while (!trimmed.empty() && (trimmed.back() == ' ' || trimmed.back() == '\t')) trimmed.pop_back();
    if (trimmed.empty()) return name + ".git";
    const char last = trimmed.back();
    if (last == '/' || last == '\\' || last == ':') return trimmed + name + ".git";
    const auto remote = GitRemote::parse(trimmed);
    // git@host (no path yet) takes host:name.git
    if (!remote && trimmed.find(':') == std::string::npos && trimmed.find('@') != std::string::npos)
        return trimmed + ":" + name + ".git";
    const char separator = remote && remote->isLocal() && trimmed.find('\\') != std::string::npos ? '\\' : '/';
    return trimmed + separator + name + ".git";
}

std::string gitRepositoryName(const std::string& playlistName) {
    std::string name;
    bool dash = false;
    for (unsigned char c : playlistName) {
        if (std::isalnum(c) && c < 0x80) {
            if (dash && !name.empty()) name += '-';
            name += static_cast<char>(std::tolower(c));
            dash = false;
        } else {
            dash = true;
        }
    }
    if (name.size() > 60) name.resize(60);
    while (!name.empty() && name.back() == '-') name.pop_back();
    return name.empty() ? "playlist" : name;
}

bool GitPlaylistUri::isGitPlaylistUri(const std::string& uri) {
    return remoteUrl(uri).has_value();
}

std::string GitPlaylistUri::make(const std::string& remoteUrl) {
    return kPrefix + base62::encode(remoteUrl);
}

namespace {

// Where the encoded URL starts after any spelling of the prefix; npos for none.
size_t encodedStart(const std::string& uri) {
    static const char* const kSchemes[] = {"musik:", "bungalow:", "space:", "spotify:", "spacify:"};
    static const std::string kRest = "playlist:git:";
    for (const char* scheme : kSchemes) {
        const size_t length = std::char_traits<char>::length(scheme);
        if (uri.compare(0, length, scheme) == 0 && uri.compare(length, kRest.size(), kRest) == 0)
            return length + kRest.size();
    }
    return std::string::npos;
}

} // namespace

std::optional<std::string> GitPlaylistUri::remoteUrl(const std::string& uri) {
    const size_t start = encodedStart(uri);
    if (start == std::string::npos) return std::nullopt;
    const auto url = base62::decode(uri.substr(start));
    if (!url || !GitRemote::parse(*url)) return std::nullopt;
    return url;
}

std::string GitPlaylistUri::canonicalUri(const std::string& uri) {
    return isGitPlaylistUri(uri) ? kPrefix + uri.substr(encodedStart(uri)) : uri;
}

std::optional<GitRemote> GitPlaylistUri::remote(const std::string& uri) {
    const auto url = remoteUrl(uri);
    return url ? GitRemote::parse(*url) : std::nullopt;
}

} // namespace playlist
} // namespace space

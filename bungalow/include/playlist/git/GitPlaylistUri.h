#pragma once

#include <optional>
#include <string>

namespace space {
namespace playlist {

/// The URL of a git repository, taken apart. Understands the forms git does:
///
///   https://host[:port]/owner/name.git      (also http://, git://)
///   ssh://[user@]host[:port]/owner/name.git
///   [user@]host:owner/name.git              (scp-like, as GitHub shows for SSH)
///   file:///C:/Playlists/name.git, C:\Playlists\name.git, /srv/name.git
///
/// A local path is a repository on this computer or a shared folder; it
/// works like any host, so a folder on a network drive can hold playlists.
struct GitRemote {
    std::string url;      ///< as given
    std::string scheme;   ///< "https", "http", "ssh", "git" or "file"
    std::string user;     ///< "git" in git@github.com:..., else usually ""
    std::string host;     ///< lowercase, without the port; "" for "file"
    std::string port;     ///< "" for the default
    std::string path;     ///< after the host, without a leading '/': "owner/name.git";
                          ///< for "file", the whole local path
    bool scpLike = false;

    static std::optional<GitRemote> parse(const std::string& url);

    bool isLocal() const { return scheme == "file"; }
    bool isSsh() const { return scheme == "ssh"; }
    /// The first segment of the path: the user or organisation on a hosting service.
    std::string owner() const;
    /// The last segment of the path without ".git": the repository's name.
    std::string name() const;
    /// The repository `name` next to this one (same host, owner and form).
    std::string sibling(const std::string& name) const;
    /// The URL in a normalized form, for comparing: lowercase host, no
    /// trailing ".git" or '/'.
    std::string key() const;
};

/// The URL of the repository `name` under `base`, the folder or account the
/// user keeps their playlists in ("git@github.com:alice", "https://example.org/alice/",
/// "D:\Playlists"): `base`/`name`.git.
std::string joinGitBase(const std::string& base, const std::string& name);

/// A repository name made from a playlist name: lowercase letters, digits
/// and dashes, never empty.
std::string gitRepositoryName(const std::string& playlistName);

/// The URI of the playlist in a git repository: the repository's URL,
/// base62 encoded (RFC-0001 §4.1), after musik:playlist:git:. Readers also
/// take the scheme aliases navigation uses (bungalow:, space:, spotify:,
/// spacify:), as for federated links; canonicalUri() spells it as musik:.
struct GitPlaylistUri {
    static constexpr const char* kPrefix = "musik:playlist:git:";

    static bool isGitPlaylistUri(const std::string& uri);
    static std::string make(const std::string& remoteUrl);
    /// `uri` with the musik: scheme; `uri` as it is when it isn't a git playlist URI.
    static std::string canonicalUri(const std::string& uri);
    /// The repository's URL; nullopt when `uri` is not a git playlist URI or
    /// doesn't decode to a repository URL.
    static std::optional<std::string> remoteUrl(const std::string& uri);
    static std::optional<GitRemote> remote(const std::string& uri);
};

} // namespace playlist
} // namespace space

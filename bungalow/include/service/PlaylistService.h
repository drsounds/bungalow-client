#pragma once

#include "playlist/Playlist.h"
#include "service/Service.h"

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace space {
namespace service {

/// Playlist capability: a back-end that hosts playlists, each named by a URI
/// it recognises. The built-in ones are the local store
/// (playlist::LocalPlaylistService) and git repositories
/// (playlist::GitPlaylistService and its per-host subclasses); plugins add
/// more, in C++ through com::IPlaylistService or in Python by overriding the
/// playlist methods of bungalow.Service. Callers find the one for a URI with
/// playlist::playlistServiceFor().
///
/// Playlists are based on changes and revisions. Every edit is a list of
/// playlist::PlaylistChange applied with applyChanges(); the convenience
/// mutators below only build such lists. A service that is event sourced
/// (isVersioned()) also keeps the history, like git: the revisions with
/// their changes, the playlist as of any revision (getSnapshot()), taking
/// revisions made elsewhere (receiveRevisions()) and exchanging them with
/// where the playlist is hosted (sync()).
///
/// Authorization: what the user may do with each playlist is getPermissions().
/// authorize() asks for what is missing; by default that means signing in
/// (the Service's AuthAspect). Services override both to suit their hosts.
///
/// Threading: reads, permissions and changes work on what the service holds
/// locally and are called on the UI thread, so they must not wait on the
/// network. sync(), forkPlaylist() and requestMerge() may, and are called on
/// a background thread, as is createPlaylist() of a versioned service (which
/// may publish the repository as it makes it). A service that is called on
/// both guards its state.
///
/// Failures throw std::runtime_error with a message for the user. The
/// defaults of the optional features throw "not supported".
class PlaylistService : public virtual Service {
public:
    using Playlist = playlist::Playlist;
    using PlaylistItem = playlist::PlaylistItem;
    using PlaylistChange = playlist::PlaylistChange;
    using PlaylistRevision = playlist::PlaylistRevision;

    /// What the user may do with a playlist.
    enum Permission : uint32_t {
        None   = 0,
        Read   = 1u << 0,  ///< open it
        Write  = 1u << 1,  ///< change it
        Delete = 1u << 2,  ///< delete it from where it is hosted
        Share  = 1u << 3,  ///< hand out its URI for others to open
        Fork   = 1u << 4,  ///< make a copy of their own, with its history
    };
    using Permissions = uint32_t;

    /// What the service can do beyond reading.
    enum Feature : uint32_t {
        CreatesPlaylists = 1u << 0,
        Versioned        = 1u << 1,  ///< event sourced: history, snapshots, sync
        Forks            = 1u << 2,
        MergeRequests    = 1u << 3,  ///< proposes a fork's changes to its origin
    };
    using Features = uint32_t;

    // ── Hosting ──────────────────────────────────────────────────────────────

    /// How well the service handles the playlist `uri`: 0 not at all, more
    /// the more specifically. Of several, the highest one hosts it, so a
    /// service for one git host outranks the one for any git repository.
    virtual int matchUri(const std::string& uri) const = 0;

    virtual Features getFeatures() const { return 0; }

    /// The user's own playlists here. May be summaries without items.
    virtual std::vector<Playlist> getPlaylists() { return {}; }

    /// The playlist as the service has it now, nullopt when it has none by
    /// that URI (yet: a versioned one may only have it after sync()).
    virtual std::optional<Playlist> getPlaylist(const std::string& uri) = 0;

    // ── Authorization ────────────────────────────────────────────────────────

    virtual Permissions getPermissions(const std::string& /*uri*/) const { return Read; }
    bool can(const std::string& uri, Permission permission) const {
        return (getPermissions(uri) & permission) == permission;
    }

    /// Asks for the permissions in `wanted` that the user lacks. UI thread;
    /// `done` runs on it later with whether they are granted now, and why not.
    /// The default signs in when that is possible and the user isn't yet.
    virtual void authorize(const std::string& uri, Permissions wanted,
                           std::function<void(bool granted, const std::string& error)> done);

    // ── Editing ──────────────────────────────────────────────────────────────

    /// Creates an empty playlist owned by the user. Returns its URI.
    virtual std::string createPlaylist(const std::string& name);

    /// Deletes the playlist, or for one hosted elsewhere forgets the
    /// service's copy of it.
    virtual void deletePlaylist(const std::string& uri);

    /// Applies `changes` in order, as one revision described by `message`
    /// ("" for a description of the changes). Returns the new revision, ""
    /// for an unversioned service. Throws when the user may not change the
    /// playlist or a change doesn't fit it; nothing is changed then.
    virtual std::string applyChanges(const std::string& uri, const std::vector<PlaylistChange>& changes,
                                     const std::string& message);

    // Convenience: each builds the changes and applies them.
    std::string rename(const std::string& uri, const std::string& name);
    std::string insertItems(const std::string& uri, int position, const std::vector<PlaylistItem>& items);
    std::string insertRefs(const std::string& uri, int position, const std::vector<std::string>& refs);
    std::string removeRows(const std::string& uri, const std::vector<int>& rows);
    /// Moves `rows` to stand together before `position`; `newRows`, when
    /// given, receives where they end up.
    std::string moveRows(const std::string& uri, const std::vector<int>& rows, int position,
                         std::vector<int>* newRows = nullptr);

    // ── Revisions (event-sourced services) ───────────────────────────────────

    bool isVersioned() const { return (getFeatures() & Versioned) != 0; }

    /// The current revision, "" when there is none.
    virtual std::string getHead(const std::string& uri);

    /// The revisions newest first, each with its changes: from the head back
    /// to (not including) `since`, or to the first one when `since` is "",
    /// at most `limit` of them.
    virtual std::vector<PlaylistRevision> getRevisions(const std::string& uri, const std::string& since = "",
                                                       int limit = 50);

    /// The playlist as it was at `revision`.
    virtual std::optional<Playlist> getSnapshot(const std::string& uri, const std::string& revision);

    /// Takes revisions made elsewhere, oldest first, and records them on top
    /// of the head, replaying their changes (which are adjusted to where the
    /// items are now). Returns the new head.
    virtual std::string receiveRevisions(const std::string& uri, const std::vector<PlaylistRevision>& revisions);

    /// Exchanges revisions with where the playlist is hosted: takes theirs,
    /// merging them with the user's, and gives the user's when the user may
    /// write. Returns whether the playlist changed here. Background thread.
    virtual bool sync(const std::string& uri);

    // ── Sharing ──────────────────────────────────────────────────────────────

    /// Makes a copy of the playlist that the user owns, with its history, and
    /// returns its URI. Background thread.
    virtual std::string forkPlaylist(const std::string& uri);

    /// Proposes the changes of the fork `uri` to the playlist it was forked
    /// from. Returns a URL where the request can be followed. Background thread.
    virtual std::string requestMerge(const std::string& uri, const std::string& title, const std::string& body);
};

} // namespace service
} // namespace space

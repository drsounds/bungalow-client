#pragma once

#include <nlohmann/json_fwd.hpp>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

namespace space {
namespace playlist {

/// One entry of a playlist: the content URI it refers to (normally a musik:
/// or bungalow: URI, but any URI a view can resolve), plus what is known
/// about it for showing it before it is resolved. Only the URI is required.
struct PlaylistItem {
    std::string uri;
    std::string title;
    std::string creator;     ///< the credited artists, as displayed
    int64_t     durationMs = 0;

    PlaylistItem() = default;
    explicit PlaylistItem(std::string uri) : uri(std::move(uri)) {}

    bool operator==(const PlaylistItem& o) const {
        return uri == o.uri && title == o.title && creator == o.creator && durationMs == o.durationMs;
    }
    bool operator!=(const PlaylistItem& o) const { return !(*this == o); }
};

/// A playlist as one of its revisions has it.
struct Playlist {
    std::string uri;
    std::string name;
    std::string description;
    std::string owner;       ///< who it belongs to, as the service names them
    std::string revision;    ///< the revision this is, "" for an unversioned service
    std::vector<PlaylistItem> items;

    /// The URIs of the items, in order.
    std::vector<std::string> refs() const;
};

/// One change to a playlist. A playlist's history is the changes made to it,
/// grouped into revisions; every edit, local or received, is expressed as
/// changes so a service can record, replay and merge them.
///
/// Positions are 0-based indices into the playlist as it is when the change
/// is applied, so the changes of one revision apply in order.
///
/// A removal or move may also name the items it means (`items`, `count` of
/// them, as diff() makes them). Such a change applies only where it finds
/// them, and replayChange() looks for them where they are now, so it can
/// be replayed without the playlist it was made on, as received revisions are.
struct PlaylistChange {
    enum class Kind {
        Rename,    ///< text is the new name
        Describe,  ///< text is the new description
        Insert,    ///< items are inserted before position (size() appends)
        Remove,    ///< count items are removed from position
        Move,      ///< count items at position are taken out, then put back at
                   ///< destination, an index into the list without them
    };

    Kind kind = Kind::Insert;
    int  position = 0;
    int  count = 0;
    int  destination = 0;
    std::string text;
    std::vector<PlaylistItem> items;

    static PlaylistChange rename(std::string name);
    static PlaylistChange describe(std::string description);
    static PlaylistChange insert(int position, std::vector<PlaylistItem> items);
    static PlaylistChange remove(int position, int count = 1);
    static PlaylistChange move(int position, int count, int destination);

    bool operator==(const PlaylistChange& o) const;
    bool operator!=(const PlaylistChange& o) const { return !(*this == o); }
};

/// A revision: the changes made at once, by one author, on top of the
/// revisions named as parents (a merge has two). Ids are the service's own,
/// e.g. a git commit id.
struct PlaylistRevision {
    std::string id;
    std::vector<std::string> parents;
    std::string author;
    int64_t     timestamp = 0;   ///< seconds since 1970-01-01 UTC
    std::string message;
    std::vector<PlaylistChange> changes;
};

/// Applies `change` to `playlist`. False, leaving it unchanged, when the
/// change doesn't fit it (a position out of range).
bool applyChange(Playlist& playlist, const PlaylistChange& change);
/// Applies `changes` in order; false, leaving `playlist` unchanged, when any
/// doesn't fit.
bool applyChanges(Playlist& playlist, const std::vector<PlaylistChange>& changes);

/// Applies `change` to a playlist that may have changed since the change
/// was made: positions are clamped to the playlist, and a removal or move
/// finds the items it meant by their URIs when they have shifted. Returns
/// false only for a change with nothing left to do (its items are gone).
bool replayChange(Playlist& playlist, const PlaylistChange& change, const Playlist& madeOn);

/// The changes that turn `from` into `to`: a rename and a new description
/// when those differ, then the removals and insertions of a shortest edit
/// script over the items.
std::vector<PlaylistChange> diff(const Playlist& from, const Playlist& to);

/// A three-way merge: what changed from `base` to `ours`, replayed onto
/// `theirs`. Used when two copies of a playlist were changed apart.
Playlist merge(const Playlist& base, const Playlist& ours, const Playlist& theirs);

/// The changes that remove the given rows (any order, duplicates ignored):
/// one removal per run of adjacent rows, from the bottom up.
std::vector<PlaylistChange> removeRows(std::vector<int> rows, int size);
/// The changes that move the given rows, in their order, to stand together
/// before `position` (an index into the list as it is now). `newRows`, when
/// given, receives the rows they end up at.
std::vector<PlaylistChange> moveRows(std::vector<int> rows, int position, int size,
                                     std::vector<int>* newRows = nullptr);

/// A one-line description of changes, for a revision message.
std::string describe(const std::vector<PlaylistChange>& changes);

// ── JSON, the form playlists take across the plugin boundary ────────────────
//
//   Playlist  {"uri", "name", "description", "owner", "revision",
//              "items": [Item...]}
//   Item      {"uri", "title", "creator", "durationMs"}
//   Change    {"op": "rename", "name"} | {"op": "describe", "description"}
//             | {"op": "insert", "position", "items": [Item...]}
//             | {"op": "remove", "position", "count"}
//             | {"op": "move", "position", "count", "destination"}
//   Revision  {"id", "parents": [id...], "author", "timestamp", "message",
//              "changes": [Change...]}
//
// Only "uri" of an item and "op" of a change are required. The readers throw
// std::invalid_argument for anything else that isn't of this form.

nlohmann::json toJson(const PlaylistItem& item);
nlohmann::json toJson(const Playlist& playlist);
nlohmann::json toJson(const PlaylistChange& change);
nlohmann::json toJson(const PlaylistRevision& revision);
nlohmann::json toJson(const std::vector<PlaylistChange>& changes);
nlohmann::json toJson(const std::vector<PlaylistRevision>& revisions);

PlaylistItem itemFromJson(const nlohmann::json& json);
Playlist playlistFromJson(const nlohmann::json& json);
PlaylistChange changeFromJson(const nlohmann::json& json);
PlaylistRevision revisionFromJson(const nlohmann::json& json);
std::vector<PlaylistChange> changesFromJson(const nlohmann::json& json);
std::vector<PlaylistRevision> revisionsFromJson(const nlohmann::json& json);

} // namespace playlist
} // namespace space

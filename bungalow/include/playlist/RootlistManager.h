#pragma once

#include "Database.h"

#include <string>
#include <vector>

namespace space {
namespace playlist {

/// The user's rootlist (bungalow:rootlist): the ordered list of playlist URIs
/// shown at the end of the sidebar. It only lists them; the playlists
/// themselves belong to the PlaylistService that hosts each URI (see
/// playlistServiceFor()): the user's local ones, git repositories they own
/// or subscribe to, a plugin's. Every change fires RootlistEvents.
class RootlistManager {
public:
    RootlistManager() = delete;

    static constexpr const char* kRootlistUri = "bungalow:rootlist";

    /// The rootlist, top first.
    static std::vector<Database::RootlistNode> nodes(Database& db);
    static bool contains(Database& db, const std::string& uri);

    /// Lists `uri` under `title` at `position` (0 = top). False when it is
    /// listed already or can't be stored.
    static bool add(Database& db, const std::string& uri, const std::string& title, int position = 0);
    /// Retitles a node.
    static void rename(Database& db, const std::string& uri, const std::string& title);
    /// Moves a node to position (0 = top).
    static void move(Database& db, const std::string& uri, int position);
    /// Takes a node off the rootlist. The playlist itself stays.
    static void remove(Database& db, const std::string& uri);

    /// Relists playlists created before they were federated
    /// (bungalow:playlist:<uuid>) under their federated link, owned by handle.
    static void migrateLegacyUris(Database& db, const std::string& handle);

    /// The id of the playlist a federated link points to, or "" for any other URI.
    static std::string playlistId(const std::string& uri);
};

} // namespace playlist
} // namespace space

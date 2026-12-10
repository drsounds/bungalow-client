#pragma once

#include "service/PlaylistService.h"

#include <functional>
#include <string>

class Database;

namespace space {
namespace playlist {

/// The user's own playlists in the local database: what the playlist
/// subsystem did before it was split into services (the counterpart of the
/// Java client's LocalPlaylistService). Hosts federated links (RFC-0001):
///
///   musik:federated:user:<handle>:playlist:<uuid>          hosted here
///   musik:federated:user:<handle>:playlist:<uuid>:<body>   carried by the link
///
/// A hosted link to a playlist in the database is the user's: it may be read,
/// changed, deleted, shared and forked. A link with a body is someone else's
/// playlist, read from the link itself; it may be read and forked into one
/// of the user's own. It is not versioned: changes apply in place, and the
/// playlist has no history.
class LocalPlaylistService final : public service::PlaylistService {
public:
    /// `handle` gives the federated handle new playlists are made under.
    LocalPlaylistService(Database& db, std::function<std::string()> handle);

    static constexpr const char* kId = "bungalow.local.playlists";

    std::string getId() const override { return kId; }
    std::string getName() const override { return "Your Playlists"; }
    std::string getIconPath() const override { return "icons/MusicNote.svg"; }

    int matchUri(const std::string& uri) const override;
    Features getFeatures() const override { return CreatesPlaylists | Forks; }

    std::vector<Playlist> getPlaylists() override;
    std::optional<Playlist> getPlaylist(const std::string& uri) override;
    Permissions getPermissions(const std::string& uri) const override;

    std::string createPlaylist(const std::string& name) override;
    void deletePlaylist(const std::string& uri) override;
    std::string applyChanges(const std::string& uri, const std::vector<PlaylistChange>& changes,
                             const std::string& message) override;
    /// Copies the playlist into a new one of the user's own.
    std::string forkPlaylist(const std::string& uri) override;

    /// Whether `uri` names one of the user's playlists in the database.
    bool isOwn(const std::string& uri) const;

private:
    Database&                    m_db;
    std::function<std::string()> m_handle;
};

} // namespace playlist
} // namespace space

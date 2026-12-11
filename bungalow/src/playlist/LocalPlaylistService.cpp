#include "playlist/LocalPlaylistService.h"

#include "playlist/PlaylistPolicy.h"
#include "playlist/Upsl.h"

#include "Database.h"

#include <stdexcept>

namespace space {
namespace playlist {

LocalPlaylistService::LocalPlaylistService(Database& db, std::function<std::string()> handle)
    : m_db(db), m_handle(std::move(handle)) {}

int LocalPlaylistService::matchUri(const std::string& uri) const {
    return Upsl::isUpsl(uri) ? 1 : 0;
}

bool LocalPlaylistService::isOwn(const std::string& uri) const {
    const auto upsl = Upsl::parse(uri);
    return upsl && !upsl->embedded && !m_db.getPlaylistName(upsl->playlistId).empty();
}

std::vector<service::PlaylistService::Playlist> LocalPlaylistService::getPlaylists() {
    std::vector<Playlist> out;
    for (const auto& node : m_db.getRootlist()) {
        if (!isOwn(node.uri)) continue;
        if (auto playlist = getPlaylist(node.uri)) out.push_back(std::move(*playlist));
    }
    return out;
}

std::optional<service::PlaylistService::Playlist> LocalPlaylistService::getPlaylist(const std::string& uri) {
    const auto upsl = Upsl::parse(uri);
    if (!upsl) return std::nullopt;
    Playlist playlist;
    playlist.uri = Upsl::canonicalUri(uri);
    playlist.owner = upsl->handle;
    if (upsl->embedded) {
        playlist.name = upsl->name.empty() ? "Untitled playlist" : upsl->name;
        playlist.description = upsl->description;
        for (const auto& ref : upsl->refs) playlist.items.emplace_back(ref);
        return playlist;
    }
    playlist.name = m_db.getPlaylistName(upsl->playlistId);
    if (playlist.name.empty()) return std::nullopt;
    playlist.description = m_db.getPlaylistDescription(upsl->playlistId);
    std::vector<std::string> refs;
    if (!m_db.getPlaylistRefs(upsl->playlistId, refs)) throw std::runtime_error("Could not load this playlist.");
    for (const auto& ref : refs) playlist.items.emplace_back(ref);
    return playlist;
}

service::PlaylistService::Permissions LocalPlaylistService::getPermissions(const std::string& uri) const {
    if (isOwn(uri)) return Read | Write | Delete | Share | Fork;
    const auto upsl = Upsl::parse(uri);
    if (upsl && upsl->embedded) return Read | Share | Fork;
    return Read;
}

std::string LocalPlaylistService::createPlaylist(const std::string& name) {
    policy::checkName(name);
    const std::string handle = m_handle ? m_handle() : Upsl::defaultHandle();
    const std::string id = m_db.createPlaylist(name, handle);
    if (id.empty()) throw std::runtime_error("The playlist could not be created.");
    return Upsl::hostedUri(handle, id);
}

void LocalPlaylistService::deletePlaylist(const std::string& uri) {
    if (!isOwn(uri)) throw std::runtime_error("Only your own playlists can be deleted.");
    m_db.deletePlaylist(Upsl::parse(uri)->playlistId);
}

std::string LocalPlaylistService::applyChanges(const std::string& uri, const std::vector<PlaylistChange>& changes,
                                               const std::string&) {
    if (!isOwn(uri)) throw std::runtime_error("Only your own playlists can be changed.");
    policy::checkChanges(changes);
    const auto before = getPlaylist(uri);
    if (!before) throw std::runtime_error("This playlist could not be found.");
    Playlist after = *before;
    if (!playlist::applyChanges(after, changes))
        throw std::runtime_error("The playlist has changed; the change no longer fits it.");
    policy::checkSize(after);

    const std::string id = Upsl::parse(uri)->playlistId;
    if (after.items != before->items && !m_db.setPlaylistRefs(id, after.refs()))
        throw std::runtime_error("The playlist could not be saved.");
    if (after.name != before->name) m_db.renamePlaylist(id, after.name);
    if (after.description != before->description) m_db.setPlaylistDescription(id, after.description);
    return {};
}

std::string LocalPlaylistService::forkPlaylist(const std::string& uri) {
    const auto source = getPlaylist(uri);
    if (!source) throw std::runtime_error("This playlist could not be found.");
    const std::string copy = createPlaylist(source->name);
    std::vector<PlaylistChange> changes;
    if (!source->description.empty()) changes.push_back(PlaylistChange::describe(source->description));
    if (!source->items.empty()) changes.push_back(PlaylistChange::insert(0, source->items));
    if (!changes.empty()) applyChanges(copy, changes, {});
    return copy;
}

} // namespace playlist
} // namespace space

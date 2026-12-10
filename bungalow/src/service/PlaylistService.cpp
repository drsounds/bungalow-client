#include "service/PlaylistService.h"

#include <stdexcept>

namespace space {
namespace service {
namespace {

[[noreturn]] void unsupported(const Service& service, const char* what) {
    throw std::runtime_error(service.getName() + " can't " + what);
}

} // namespace

void PlaylistService::authorize(const std::string& uri, Permissions wanted,
                                std::function<void(bool, const std::string&)> done) {
    if ((getPermissions(uri) & wanted) == wanted) {
        if (done) done(true, {});
        return;
    }
    if (!supportsLogin() || isLoggedIn()) {
        if (done) done(false, "You may not do that with this playlist.");
        return;
    }
    login(
        [this, uri, wanted, done](const SPSession&) {
            const bool granted = (getPermissions(uri) & wanted) == wanted;
            if (done) done(granted, granted ? std::string() : "You may not do that with this playlist.");
        },
        [done](const std::string& error) {
            if (done) done(false, error);
        });
}

std::string PlaylistService::createPlaylist(const std::string&) { unsupported(*this, "create playlists"); }

void PlaylistService::deletePlaylist(const std::string&) { unsupported(*this, "delete playlists"); }

std::string PlaylistService::applyChanges(const std::string&, const std::vector<PlaylistChange>&,
                                          const std::string&) {
    unsupported(*this, "change playlists");
}

std::string PlaylistService::rename(const std::string& uri, const std::string& name) {
    return applyChanges(uri, {PlaylistChange::rename(name)}, {});
}

std::string PlaylistService::insertItems(const std::string& uri, int position,
                                         const std::vector<PlaylistItem>& items) {
    if (items.empty()) return getHead(uri);
    // Past the end appends.
    const auto current = getPlaylist(uri);
    if (!current) throw std::runtime_error("This playlist could not be found.");
    const int size = static_cast<int>(current->items.size());
    if (position < 0 || position > size) position = size;
    return applyChanges(uri, {PlaylistChange::insert(position, items)}, {});
}

std::string PlaylistService::insertRefs(const std::string& uri, int position, const std::vector<std::string>& refs) {
    std::vector<PlaylistItem> items;
    for (const auto& ref : refs) items.emplace_back(ref);
    return insertItems(uri, position, items);
}

std::string PlaylistService::removeRows(const std::string& uri, const std::vector<int>& rows) {
    const auto current = getPlaylist(uri);
    if (!current) throw std::runtime_error("This playlist could not be found.");
    const auto changes = playlist::removeRows(rows, static_cast<int>(current->items.size()));
    if (changes.empty()) return getHead(uri);
    return applyChanges(uri, changes, {});
}

std::string PlaylistService::moveRows(const std::string& uri, const std::vector<int>& rows, int position,
                                      std::vector<int>* newRows) {
    const auto current = getPlaylist(uri);
    if (!current) throw std::runtime_error("This playlist could not be found.");
    const auto changes = playlist::moveRows(rows, position, static_cast<int>(current->items.size()), newRows);
    if (changes.empty()) return getHead(uri);
    return applyChanges(uri, changes, {});
}

std::string PlaylistService::getHead(const std::string&) { return {}; }

std::vector<PlaylistService::PlaylistRevision> PlaylistService::getRevisions(const std::string&, const std::string&,
                                                                             int) {
    return {};
}

std::optional<PlaylistService::Playlist> PlaylistService::getSnapshot(const std::string& uri,
                                                                      const std::string& revision) {
    // Unversioned: there is only the playlist as it is.
    if (revision.empty() || revision == getHead(uri)) return getPlaylist(uri);
    return std::nullopt;
}

std::string PlaylistService::receiveRevisions(const std::string&, const std::vector<PlaylistRevision>&) {
    unsupported(*this, "take revisions");
}

bool PlaylistService::sync(const std::string&) { return false; }

std::string PlaylistService::forkPlaylist(const std::string&) { unsupported(*this, "fork playlists"); }

std::string PlaylistService::requestMerge(const std::string&, const std::string&, const std::string&) {
    unsupported(*this, "propose changes to other playlists");
}

} // namespace service
} // namespace space

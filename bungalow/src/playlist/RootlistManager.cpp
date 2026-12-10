#include "playlist/RootlistManager.h"

#include "playlist/RootlistEvents.h"
#include "playlist/Upsl.h"

#include <algorithm>

namespace space {
namespace playlist {

std::vector<Database::RootlistNode> RootlistManager::nodes(Database& db) {
    return db.getRootlist();
}

bool RootlistManager::contains(Database& db, const std::string& uri) {
    const auto rootlist = db.getRootlist();
    return std::any_of(rootlist.begin(), rootlist.end(),
                       [&uri](const Database::RootlistNode& node) { return node.uri == uri; });
}

bool RootlistManager::add(Database& db, const std::string& uri, const std::string& title, int position) {
    if (uri.empty() || !db.insertRootlistNode(uri, title, position)) return false;
    RootlistEvents::fireChanged();
    return true;
}

void RootlistManager::rename(Database& db, const std::string& uri, const std::string& title) {
    db.renameRootlistNode(uri, title);
    RootlistEvents::fireChanged();
}

void RootlistManager::move(Database& db, const std::string& uri, int position) {
    db.moveRootlistNode(uri, position);
    RootlistEvents::fireChanged();
}

void RootlistManager::remove(Database& db, const std::string& uri) {
    db.removeRootlistNode(uri);
    RootlistEvents::fireChanged();
}

void RootlistManager::migrateLegacyUris(Database& db, const std::string& handle) {
    const std::string legacyPrefix = "bungalow:playlist:";
    bool changed = false;
    for (const auto& node : db.getRootlist()) {
        if (node.uri.rfind(legacyPrefix, 0) != 0) continue;
        const std::string id = node.uri.substr(legacyPrefix.size());
        if (id.empty() || id.find(':') != std::string::npos) continue;
        db.setRootlistNodeUri(node.uri, Upsl::hostedUri(handle, id));
        db.setPlaylistHandle(id, handle);
        changed = true;
    }
    if (changed) RootlistEvents::fireChanged();
}

std::string RootlistManager::playlistId(const std::string& uri) {
    const auto upsl = Upsl::parse(uri);
    return upsl ? upsl->playlistId : std::string();
}

} // namespace playlist
} // namespace space

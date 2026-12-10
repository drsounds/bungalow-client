#include "app/playlist/PlaylistConcept.h"

#include "app/AppContext.h"
#include "app/playlist/PlaylistServices.h"
#include "app/playlist/PlaylistView.h"
#include "concept/ConceptContext.h"
#include "feature/Feature.h"
#include "playlist/RootlistEvents.h"
#include "playlist/RootlistManager.h"
#include "service/PlaylistService.h"

#include "BungalowApp.h"
#include "ConfigView.h"
#include "Database.h"
#include "PlatformUi.h"

#include <memory>

namespace space {
namespace app {
namespace {

using playlist::RootlistManager;
using service::PlaylistService;

void showError(const std::string& message) {
    if (auto* app = BungalowApp::current()) app->showError(message);
}

// "New playlist": a name makes a playlist where the user keeps them; a
// playlist URI or a git repository's URL subscribes to that playlist.
void createOrSubscribe(const std::string& entered) {
    Database* db = database();
    if (!db) return;
    if (const std::string uri = playlists::playlistUriFor(entered); !uri.empty()) {
        auto* service = playlists::serviceFor(uri);
        const auto playlist = service ? service->getPlaylist(uri) : std::nullopt;
        RootlistManager::add(*db, uri, playlist ? playlist->name : entered, 0);
        playlists::syncLater(uri, [](bool, const std::string& error) {
            if (!error.empty()) showError("The playlist could not be fetched: " + error);
        });
        return;
    }
    std::string error;
    PlaylistService* host = playlists::hostForNewPlaylists(&error);
    if (!host) {
        showError(error);
        return;
    }
    auto added = [entered](const std::string& uri) {
        if (Database* db = database()) RootlistManager::add(*db, uri, entered, 0);
        // A new git playlist is sent to its repository right away.
        playlists::syncLater(uri, [entered](bool, const std::string& error) {
            if (!error.empty()) showError("\"" + entered + "\" is kept here until it can be sent: " + error);
        });
    };
    if (host->isVersioned()) {
        // A versioned host may publish the repository as it makes it (Radicle
        // does), so it is made on the playlist thread.
        auto uri = std::make_shared<std::string>();
        playlists::inBackground([host, entered, uri] { *uri = host->createPlaylist(entered); },
                                [added, uri](const std::string& error) {
            if (!error.empty()) showError("The playlist could not be created: " + error);
            else added(*uri);
        });
        return;
    }
    try {
        added(host->createPlaylist(entered));
    } catch (const std::exception& e) {
        showError(std::string("The playlist could not be created: ") + e.what());
    }
}

void renamePlaylist(const std::string& uri, const std::string& name) {
    Database* db = database();
    if (!db) return;
    RootlistManager::rename(*db, uri, name);
    auto* service = playlists::serviceFor(uri);
    if (!service || !service->can(uri, PlaylistService::Write)) return;
    try {
        service->rename(uri, name);
    } catch (const std::exception& e) {
        showError(std::string("The playlist could not be renamed: ") + e.what());
        return;
    }
    playlist::RootlistEvents::fireChanged();
    playlists::syncLater(uri);
}

void removePlaylist(const std::string& uri, const std::string& title) {
    Database* db = database();
    if (!db) return;
    auto* service = playlists::serviceFor(uri);
    const bool versioned = service && service->isVersioned();
    const bool own = service && service->can(uri, PlaylistService::Write);
    // A local playlist of the user's goes with it; one hosted elsewhere only
    // leaves the list (its repository stays where it is).
    const bool deletes = service && !versioned && service->can(uri, PlaylistService::Delete);
    const std::string question = deletes ? "Delete \"" + title + "\"?"
                                         : "Remove \"" + title + "\" from your playlists?";
    if (!platform::showConfirmDialog(deletes ? "Delete playlist" : "Remove playlist", question)) return;
    RootlistManager::remove(*db, uri);
    if (!service) return;
    try {
        // The copy of someone else's is forgotten; the user's own copy is kept
        // until it is surely sent, so nothing of theirs is lost.
        if (deletes || (versioned && !own && service->can(uri, PlaylistService::Delete)))
            service->deletePlaylist(uri);
    } catch (const std::exception& e) {
        showError(e.what());
    }
}

/// The rootlist, after a gap at the end of the sidebar: "New playlist"
/// first, then the playlists in the user's order.
class RootlistFeature : public feature::Feature {
public:
    std::string getId() const override { return "playlist.rootlist"; }
    std::string getName() const override { return "Rootlist"; }

    std::vector<navigation::SidebarNode> getSidebarNodes() const override {
        navigation::SidebarNode section("ROOTLIST");
        section.setSpacer(true);

        navigation::SidebarNode newPlaylist("New playlist", RootlistManager::kRootlistUri);
        newPlaylist.setIconPath("icons/Document.svg")
            .setEditOnClick(true)
            .setOnRename([](const std::string& name) { createOrSubscribe(name); });
        section.addChild(std::move(newPlaylist));

        Database* db = database();
        if (!db) return {section};
        for (const auto& node : RootlistManager::nodes(*db)) {
            const std::string uri = node.uri;
            const std::string title = node.title;
            navigation::SidebarNode item(title, uri);
            item.setIconPath("icons/MusicNote.svg")
                .setOnRename([uri](const std::string& name) { renamePlaylist(uri, name); })
                .setOnMove([uri](int index) {
                    if (Database* db = database()) RootlistManager::move(*db, uri, index);
                })
                .setOnRemove([uri, title] { removePlaylist(uri, title); });
            section.addChild(std::move(item));
        }
        return {section};
    }
};

} // namespace

void PlaylistConcept::onActivate(concepts::ConceptContext& ctx) {
    m_ctx = &ctx;
    // Playlists made before they were federated become the user's.
    if (Database* db = database())
        playlist::RootlistManager::migrateLegacyUris(*db, views::ConfigView::getFederatedHandle());

    m_view = new PlaylistView(ctx.viewStack(), database());
    ctx.registerView(m_view);
    ctx.registerFeature(std::make_unique<RootlistFeature>());

    m_rootlistListener = playlist::RootlistEvents::addListener([this] {
        if (!m_ctx) return;
        m_ctx->refreshSidebar();
        if (m_view) m_view->refresh();
    });

    // Bring the versioned playlists up to date: the user's are sent, the
    // ones they follow fetched.
    if (Database* db = database())
        for (const auto& node : RootlistManager::nodes(*db)) playlists::syncLater(node.uri);
}

void PlaylistConcept::onDeactivate() {
    playlist::RootlistEvents::removeListener(m_rootlistListener);
    m_rootlistListener = 0;
    m_view = nullptr;
    m_ctx = nullptr;
}

} // namespace app
} // namespace space

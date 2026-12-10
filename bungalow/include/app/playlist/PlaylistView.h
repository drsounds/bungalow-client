#pragma once

#include "app/library/MusicBrowseView.h"

#include <memory>
#include <string>

class Database;

namespace space {
namespace service { class PlaylistService; }

namespace app {

/// Any playlist a PlaylistService hosts: the user's local ones and federated
/// links (RFC-0001), git repositories (musik:playlist:git:…), a plugin's.
/// Each item's URI is listed as a PlaylistItemRow around the entity it
/// refers to; rows are playable when that entity is.
///
/// Edits (drops, deletes, reorders) are changes the service records; the
/// user may make them where the service says they may write. A versioned
/// playlist is synced when it is opened, which pulls its host's changes, and
/// after each edit, which pushes the user's. The "…" button offers the rest:
/// subscribing (adding it to the rootlist), forking, proposing a fork's
/// changes, fetching and the history, from which an earlier revision can be
/// restored.
class PlaylistView : public views::MusicBrowseView {
public:
    PlaylistView(SPElement* parent, Database* db);
    ~PlaylistView() override;

    bool acceptsUri(const std::string& uri) override;
    void navigate(const std::string& uri) override;
    /// Shows the current playlist again, e.g. after a rename.
    using MusicBrowseView::refresh;

protected:
    void reload() override;
    void onActivate(Page& page, int row) override;
    void onContextMenu(Page& page, int row) override;
    void onToolButton(const std::string& id) override;
    bool acceptsDrop() const override;
    bool onDropRefs(const std::vector<std::string>& refs, int position) override;
    bool onMoveRows(const std::vector<int>& rows, int position, std::vector<int>& newRows) override;
    std::function<void()> onDeleteRows(Page& page, const std::vector<int>& rows) override;
    /** Taking an entry out of a playlist is cheap to undo, so it goes without asking. */
    bool confirmsDelete() const override { return false; }

private:
    service::PlaylistService* service() const;
    /// Pulls the host's changes (versioned playlists).
    void fetch(bool reportErrors);
    /// After the user changed the playlist: pushes it (versioned playlists).
    void send();
    void showActions();
    void fork();
    void proposeChanges();
    void showHistory();

    std::string m_uri;
    bool m_fetching = false;   // fetching a playlist not here yet
    // Whether the view still exists, for work finishing on another thread.
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace app
} // namespace space

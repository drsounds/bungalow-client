#pragma once

#include "app/catalogue/CatalogueLookup.h"
#include "app/library/MusicBrowseView.h"

#include <memory>
#include <string>

class Database;

namespace space {
namespace app {

/// A federated playlist, musik:federated:user:<handle>:playlist:<uuid>[:<body>]
/// (RFC-0001). A link with an embedded body shows the playlist it carries;
/// a hosted link shows the user's own playlist with that id from the
/// database. Each stored URI is listed as a PlaylistItemRow around the entity
/// it refers to: the library's, else what the entity registry has from the
/// catalogues. A musik: URI neither knows is looked up in the catalogues and
/// filled in when they answer. Rows are playable when their entity is.
class PlaylistView : public views::MusicBrowseView {
public:
    PlaylistView(SPElement* parent, Database* db);

    bool acceptsUri(const std::string& uri) override;
    void navigate(const std::string& uri) override;
    /// Shows the current playlist again, e.g. after a rename.
    using MusicBrowseView::refresh;

protected:
    void reload() override;
    void onActivate(Page& page, int row) override;
    void onToolButton(const std::string& id) override;
    bool acceptsDrop() const override;
    bool onDropRefs(const std::vector<std::string>& refs, int position) override;
    bool onMoveRows(const std::vector<int>& rows, int position, std::vector<int>& newRows) override;
    std::function<void()> onDeleteRows(Page& page, const std::vector<int>& rows) override;
    /** Taking an entry out of a playlist is cheap to undo, so it goes without asking. */
    bool confirmsDelete() const override { return false; }

private:
    std::string m_uri;
    // Destroyed with the view, so its callback never outlives it.
    std::unique_ptr<catalogue::CatalogueLookup> m_lookup;
};

} // namespace app
} // namespace space

#pragma once

#include "app/catalogue/ReleaseEntities.h"
#include "app/library/MusicBrowseView.h"
#include "SPTabBarElement.h"

#include <memory>
#include <vector>

namespace space {
class MusicEntityRepository;

namespace app {
namespace catalogue {

/// What the library holds of release @p upc, as a source: its tracks with their files and saves.
/// Not found when the library hasn't got it.
SourceRelease libraryRelease(const MusicEntityRepository& library, const std::string& upc);

/// What the release view and the artist view share: a page of release blocks (ReleaseDataSource)
/// whose rows play, save and open like the library's tracks. Read-only: nothing is deleted here.
class ReleaseTableView : public views::MusicBrowseView {
public:
    ReleaseTableView(SPElement* parent, Database* db, const std::string& pageTitle, const std::string& pageUri,
                     bool withStatus = false);

protected:
    void onActivate(Page& page, int row) override;
    void onContextMenu(Page& page, int row) override;
    std::function<void()> onDeleteRows(Page&, const std::vector<int>&) override { return {}; }
    bool confirmsDelete() const override { return false; }

    /// Whether a release's menu offers "Go to Release" (the artist view does; the release view is there).
    virtual bool linksToReleases() const { return false; }
    /// Name the view at the right of the tab bar.
    void setViewTitle(std::vector<SPTabTitlePart> parts);
    /// The blocks, replacing what was shown.
    void showReleases(std::vector<std::shared_ptr<const AssembledRelease>> releases);
    ReleaseDataSource& releases() { return *m_source; }
    Page& page() { return *m_pages.front(); }

private:
    ReleaseDataSource* m_source = nullptr;
};

} // namespace catalogue
} // namespace app
} // namespace space

#include "app/catalogue/ReleaseTableView.h"

#include "app/catalogue/CatalogueLibrary.h"
#include "app/library/MusicEntityRepository.h"

#include "SPTabBarElement.h"
#include "SPTableElement.h"

#include "Database.h"
#include "PlatformUi.h"

namespace space {
namespace app {
namespace catalogue {

SourceRelease libraryRelease(const MusicEntityRepository& library, const std::string& upc) {
    SourceRelease source;
    source.sourceId = "library";
    source.sourceName = "Library";
    source.library = true;
    const auto release = library.release(upc);
    if (!release) return source;
    source.found = true;
    source.releaseId = upc;
    source.upc = upc;
    source.title = release->name();
    source.artist = release->artistNames();
    source.releaseDate = release->release().releaseDate;
    source.coverArt = release->release().coverArt;
    for (const auto& track : library.tracksForRelease(upc)) {
        SourceTrack entry;
        entry.recording.id = track->recording().isrc;
        entry.recording.isrc = views::displayId(track->recording().isrc); // generated keys aren't ISRCs
        entry.recording.title = track->name();
        entry.recording.artist = track->artistNames();
        entry.number = track->track().number;
        entry.trackId = track->trackId();
        entry.playUri = track->playUri();
        entry.saved = track->saved();
        source.tracks.push_back(std::move(entry));
    }
    return source;
}

ReleaseTableView::ReleaseTableView(SPElement* parent, Database* db, const std::string& pageTitle,
                                   const std::string& pageUri, bool withStatus)
    : MusicBrowseView(parent, db) {
    auto source = std::make_unique<ReleaseDataSource>();
    m_source = source.get();
    Page& added = addPage("releases", pageTitle, pageUri, std::move(source), withStatus); // titled in the tab bar
    added.table->fullView = false; // the blocks end where the releases do
    // The table is as tall as its blocks and the page around it scrolls.
    added.table->autoHeight = true;
    added.table->setFlex(0);
    added.table->getParentElement()->setOverflowY(SPOverflow::Auto);
}

void ReleaseTableView::showReleases(std::vector<std::shared_ptr<const AssembledRelease>> releases) {
    m_source->setShowTitles(linksToReleases()); // the release view's one release is named in the tab bar
    m_source->setReleases(std::move(releases));
    page().table->invalidate();
}

void ReleaseTableView::setViewTitle(std::vector<SPTabTitlePart> parts) {
    this->tabBar->setTitle(std::move(parts));
}

void ReleaseTableView::onActivate(Page& page, int row) {
    // A release plays its tracks from the first; the other copies of it are only listed.
    if (page.source->rowAs<AssembledReleaseEntity>(row)) playFrom(page, row + 1);
    else if (page.source->rowAs<AssembledTrackEntity>(row)) playFrom(page, row);
}

void ReleaseTableView::onContextMenu(Page& page, int row) {
    // Holding the entity keeps it alive when refresh() replaces the rows.
    const auto heading = page.source->rowAs<AssembledReleaseEntity>(row);
    if (heading) {
        enum { ID_PLAY = 10730, ID_OPEN };
        platform::MenuItems items = {{ID_PLAY, "Play"}};
        if (linksToReleases() && !heading->release().upc.empty()) items.push_back({ID_OPEN, "Go to Release"});
        const int picked = platform::showPopupMenu(items);
        if (picked == ID_PLAY) onActivate(page, row);
        else if (picked == ID_OPEN) open("bungalow:upc:" + heading->release().upc);
        return;
    }
    const auto track = page.source->rowAs<AssembledTrackEntity>(row);
    if (!track || !m_db) return;
    enum { ID_PLAY = 10740, ID_PLAY_WITH, ID_SAVE, ID_UNSAVE };
    platform::MenuItems items = {{ID_PLAY, "Play"}};
    items.push_back({ID_PLAY_WITH, "Play with..."});
    items.push_back({0, ""});
    if (track->saved()) items.push_back({ID_UNSAVE, "Remove from Library"});
    else items.push_back({ID_SAVE, "Save to Library"});

    const TrackVersion* library = track->libraryVersion();
    const TrackVersion* other = track->catalogueVersion();
    switch (platform::showPopupMenu(items)) {
    case ID_PLAY:
        playFrom(page, row);
        break;
    case ID_PLAY_WITH:
        playFrom(page, row, true);
        break;
    case ID_SAVE:
        if (library) m_db->ensureSave(library->track.trackId);
        else if (other) saveToLibrary(*m_db, other->track.recording);
        refresh();
        break;
    case ID_UNSAVE:
        if (library) m_db->removeSave(library->track.trackId);
        refresh();
        break;
    default:
        break;
    }
}

} // namespace catalogue
} // namespace app
} // namespace space

#include "app/catalogue/ReleaseView.h"

#include "app/catalogue/CatalogueLibrary.h"
#include "app/catalogue/ReleaseEntities.h"
#include "app/library/MusicEntityRepository.h"

#include "SPTabBarElement.h"
#include "SPTableElement.h"
#include "SPTextElement.h"

#include "Database.h"
#include "PlatformUi.h"

#include <algorithm>

namespace space {
namespace app {
namespace catalogue {

ReleaseView::ReleaseView(SPElement* parent, Database* db, service::Executor background, service::Executor ui,
                         std::function<std::vector<service::MusicCatalogueService*>()> catalogues)
    : MusicBrowseView(parent, db),
      m_background(std::move(background)),
      m_ui(std::move(ui)),
      m_catalogues(std::move(catalogues)) {
    auto source = std::make_unique<ReleaseDataSource>();
    m_source = source.get();
    Page& page = addPage("tracks", "Release", "bungalow:upc", std::move(source), true);
    page.table->fullView = false; // the blocks end where the release does
}

ReleaseView::~ReleaseView() {
    m_latest->store(0);
}

bool ReleaseView::acceptsUri(const std::string& uri) {
    return !upcFromUri(uri).empty();
}

void ReleaseView::navigate(const std::string& uri) {
    m_upc = upcFromUri(uri);
    m_answers.clear();
    m_pending = 0;
    m_latest->store(++m_sequence); // abandons the previous release's answers
    m_pages.front()->table->setRowExpanded(0, false); // the other releases belong to the previous one
    setTabBaseUri("bungalow:upc:" + m_upc);
    fetch();
    MusicBrowseView::navigate(uri);
}

void ReleaseView::fetch() {
    const auto catalogues = m_catalogues ? m_catalogues() : std::vector<service::MusicCatalogueService*>();
    m_pending = catalogues.size();
    const std::uint64_t sequence = m_sequence;
    for (auto* catalogue : catalogues) {
        const auto latest = m_latest;
        const service::Executor ui = m_ui;
        const std::string upc = m_upc;
        // A task each, so one catalogue's copy shows without waiting for the rest.
        m_background([this, catalogue, sequence, latest, ui, upc] {
            // Skip releases the user has already left: catalogues are slow to ask.
            if (latest->load() != sequence) return;
            auto answer = std::make_shared<SourceRelease>(fetchSourceRelease(*catalogue, upc));
            ui([this, sequence, latest, answer] {
                // Checked on the UI thread, where the view lives and dies.
                if (latest->load() != sequence) return;
                m_answers.push_back(std::move(*answer));
                if (m_pending > 0) --m_pending;
                refresh();
            });
        });
    }
}

SourceRelease ReleaseView::libraryRelease() const {
    SourceRelease source;
    source.sourceId = "library";
    source.sourceName = "Library";
    source.library = true;
    if (!m_db) return source;
    const MusicEntityRepository library(*m_db);
    const auto release = library.release(m_upc);
    if (!release) return source;
    source.found = true;
    source.releaseId = m_upc;
    source.title = release->name();
    source.artist = release->artistNames();
    source.releaseDate = release->release().releaseDate;
    source.coverArt = release->release().coverArt;
    for (const auto& track : library.tracksForRelease(m_upc)) {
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

void ReleaseView::reload() {
    std::vector<SourceRelease> sources;
    sources.push_back(libraryRelease());
    sources.insert(sources.end(), m_answers.begin(), m_answers.end());
    const auto release = std::make_shared<AssembledRelease>(assembleRelease(m_upc, std::move(sources)));

    m_source->setRelease(release);
    Page& page = *m_pages.front();
    this->tabBar->getTabs().front()->name = release->title.empty() ? "Release" : release->title;
    page.status->setInnerText(status());
    page.table->invalidate();
    this->pack();
}

std::string ReleaseView::status() const {
    const std::string line = "UPC " + m_upc;
    if (m_pending > 0) return line + " - asking " + std::to_string(m_pending) + " catalogue(s)...";
    for (const auto& answer : m_answers)
        if (!answer.error.empty()) return line + " - " + answer.sourceName + ": " + answer.error;
    return line;
}

void ReleaseView::onActivate(Page& page, int row) {
    // The release plays its tracks, from the first. The other copies of it are only listed.
    if (page.source->rowAs<AssembledReleaseEntity>(row)) playFrom(page, row + 1);
    else if (page.source->rowAs<AssembledTrackEntity>(row)) playFrom(page, row);
}

void ReleaseView::onContextMenu(Page& page, int row) {
    // Holding the entity keeps it alive when refresh() replaces the rows.
    const auto track = page.source->rowAs<AssembledTrackEntity>(row);
    if (!track) {
        enum { ID_PLAY = 10730 };
        if (platform::showPopupMenu({{ID_PLAY, "Play"}}) == ID_PLAY) onActivate(page, row);
        return;
    }
    if (!m_db) return;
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

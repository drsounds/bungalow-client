#include "app/catalogue/CatalogueViews.h"

#include "app/AppContext.h"
#include "app/catalogue/EntityStore.h"
#include "app/catalogue/CatalogueEntities.h"
#include "app/library/MusicEntityRepository.h"
#include "service/ServiceManager.h"

#include "SPTabBarElement.h"
#include "SPTableElement.h"
#include "SPTextElement.h"

#include "BungalowApp.h"
#include "Database.h"
#include "PlatformUi.h"

#include <exception>

namespace space {
namespace app {
namespace catalogue {
namespace {

service::MusicCatalogueService* findCatalogue(const std::string& id) {
    auto* services = serviceManager();
    if (!services) return nullptr;
    for (auto* candidate : services->getServices<service::MusicCatalogueService>())
        if (candidate->getId() == id) return candidate;
    return nullptr;
}

// Errors go to the info bar, not into the page.
void showError(const std::string& message) {
    if (auto* app = BungalowApp::current()) app->showError(message);
}

const char* noun(Kind kind) {
    switch (kind) {
        case Kind::Artists:    return "artists";
        case Kind::Releases:   return "releases";
        case Kind::Recordings: return "recordings";
    }
    return "entries";
}

} // namespace

// ── CatalogueView ────────────────────────────────────────────────────────────

CatalogueView::CatalogueView(SPElement* parent, Database* db, service::Executor background,
                             service::Executor ui, Kind kind, const std::string& title,
                             std::vector<MusicColumn> columns)
    : MusicBrowseView(parent, db), m_kind(kind), m_background(std::move(background)), m_ui(std::move(ui)) {
    addPage(noun(kind), title, "bungalow:catalog", std::move(columns), true);
    this->tabBar->addToolButton("search", "Search...");
}

CatalogueView::~CatalogueView() {
    m_latest->store(0);
}

bool CatalogueView::acceptsUri(const std::string& uri) {
    const auto parsed = CatalogueUri::parse(uri);
    return parsed && parsed->kind == m_kind;
}

void CatalogueView::navigate(const std::string& uri) {
    const auto parsed = CatalogueUri::parse(uri);
    if (!parsed) return;
    m_uri = *parsed;
    // The page as it is known, this run or an earlier one, stands until it is fetched again.
    const auto cached = EntityStore::instance().page(m_uri.toString());
    m_results = cached ? *cached : CatalogueResults();
    // A release's recordings may be known from elsewhere, such as an artist's page.
    if (!cached && m_uri.kind == Kind::Recordings && !m_uri.release.empty())
        if (const auto release = EntityStore::instance().releaseById(m_uri.serviceId, m_uri.release))
            for (const auto& track : release->tracks) m_results.recordings.push_back(track.recording);
    m_state = State::Idle;
    m_latest->store(++m_sequence); // abandons the previous page's fetch
    for (SPTab* tab : this->tabBar->getTabs())
        tab->uri = m_uri.toString();
    refresh();
}

void CatalogueView::reload() {
    if (m_state == State::Idle) fetch();
    Page& page = *m_pages.front();
    show(m_results, *page.source);
    auto* source = findCatalogue(m_uri.serviceId);
    page.status->setInnerText(source ? status(source->getName()) : "");
    page.table->invalidate();
    this->pack();
}

void CatalogueView::fetch() {
    auto* source = findCatalogue(m_uri.serviceId);
    if (!source) {
        showError("Catalogue unavailable");
        m_state = State::Failed; // asked once, not on every reload
        return;
    }
    m_state = State::Loading;
    const std::uint64_t sequence = m_sequence;
    const auto latest = m_latest;
    const service::Executor ui = m_ui;
    const CatalogueUri uri = m_uri;
    const std::string sourceName = source->getName();
    m_background([this, source, sourceName, sequence, latest, ui, uri] {
        // Skip pages the user has already left: catalogues are slow to ask.
        if (latest->load() != sequence) return;
        auto results = std::make_shared<CatalogueResults>();
        std::string error;
        try {
            *results = fetchPage(*source, uri);
        } catch (const std::exception& failure) {
            error = failure.what();
        }
        ui([this, sourceName, sequence, latest, results, error, uri] {
            // Stored even when the view has moved on.
            if (error.empty())
                EntityStore::instance().storePage(uri.toString(), uri.serviceId, sourceName, *results);
            // Checked on the UI thread, where the view lives and dies.
            if (latest->load() != sequence) return;
            // A failed fetch keeps the stale page, with the reason in the info bar.
            if (error.empty()) m_results = EntityStore::instance().page(uri.toString()).value_or(*results);
            if (!error.empty()) showError(error);
            m_state = error.empty() ? State::Loaded : State::Failed;
            refresh();
        });
    });
}

std::string CatalogueView::status(const std::string& catalogueName) const {
    const bool browsing = (m_kind == Kind::Releases && !m_uri.artist.empty()) ||
                          (m_kind == Kind::Recordings && !m_uri.release.empty());
    if (!browsing && m_uri.query.empty())
        return "Search the " + catalogueName + " catalogue for " + noun(m_kind);
    std::string line = catalogueName;
    // Nothing yet isn't nothing while the catalogue is being asked, or when it couldn't be.
    if (m_results.size() == 0 && m_state == State::Loaded) line += std::string(" - no ") + noun(m_kind);
    if (!browsing) line += " for \"" + m_uri.query + "\"";
    return line;
}

void CatalogueView::openPage(Kind kind, const std::string& artist, const std::string& release) {
    if (!m_uri.serviceId.empty())
        open(CatalogueUri{m_uri.serviceId, kind, {}, artist, release}.toString());
}

void CatalogueView::onToolButton(const std::string& id) {
    if (id != "search" || m_uri.serviceId.empty()) return;
    std::vector<platform::FormField> fields(1);
    fields[0].label = std::string("Search ") + noun(m_kind);
    fields[0].value = m_uri.query;
    fields[0].required = true;
    if (platform::showFormDialog("Search Catalogue", fields) && !fields[0].value.empty())
        open(CatalogueUri{m_uri.serviceId, m_kind, fields[0].value, {}, {}}.toString());
}

// ── Artists ──────────────────────────────────────────────────────────────────

ArtistsCatalogueView::ArtistsCatalogueView(SPElement* parent, Database* db, service::Executor background,
                                           service::Executor ui)
    : CatalogueView(parent, db, std::move(background), std::move(ui), Kind::Artists, "Artists",
                    {MusicColumn::Name, MusicColumn::Isni}) {}

void ArtistsCatalogueView::show(const CatalogueResults& results, MusicEntityDataSource& source) {
    std::vector<std::shared_ptr<const CatalogueArtistEntity>> rows;
    for (const auto& artist : results.artists)
        rows.push_back(std::make_shared<CatalogueArtistEntity>(artist));
    source.setEntities(rows);
}

void ArtistsCatalogueView::onActivate(Page& page, int row) {
    const auto entity = page.source->rowAs<CatalogueArtistEntity>(row);
    if (entity && !entity->artist().id.empty())
        openPage(Kind::Releases, entity->artist().id, {});
}

void ArtistsCatalogueView::onContextMenu(Page& page, int row) {
    enum { ID_RELEASES = 10700 };
    if (platform::showPopupMenu({{ID_RELEASES, "Show Releases"}}) == ID_RELEASES)
        onActivate(page, row);
}

// ── Releases ─────────────────────────────────────────────────────────────────

ReleasesCatalogueView::ReleasesCatalogueView(SPElement* parent, Database* db, service::Executor background,
                                             service::Executor ui)
    : CatalogueView(parent, db, std::move(background), std::move(ui), Kind::Releases, "Releases",
                    {MusicColumn::Name, MusicColumn::Artists, MusicColumn::Date, MusicColumn::Upc}) {}

void ReleasesCatalogueView::show(const CatalogueResults& results, MusicEntityDataSource& source) {
    std::vector<std::shared_ptr<const CatalogueReleaseEntity>> rows;
    for (const auto& release : results.releases)
        rows.push_back(std::make_shared<CatalogueReleaseEntity>(release));
    source.setEntities(rows);
}

void ReleasesCatalogueView::onActivate(Page& page, int row) {
    const auto entity = page.source->rowAs<CatalogueReleaseEntity>(row);
    if (!entity) return;
    // A release with a UPC opens as the release view, which puts it together from every source.
    if (!entity->release().upc.empty())
        open("bungalow:upc:" + entity->release().upc);
    else if (!entity->release().id.empty())
        openPage(Kind::Recordings, {}, entity->release().id);
}

void ReleasesCatalogueView::onContextMenu(Page& page, int row) {
    enum { ID_RELEASE = 10710, ID_RECORDINGS };
    const auto entity = page.source->rowAs<CatalogueReleaseEntity>(row);
    if (!entity) return;
    platform::MenuItems items;
    if (!entity->release().upc.empty()) items.push_back({ID_RELEASE, "Show Release"});
    if (!entity->release().id.empty()) items.push_back({ID_RECORDINGS, "Show Recordings"});
    if (items.empty()) return;
    const int picked = platform::showPopupMenu(items);
    if (picked == ID_RELEASE) onActivate(page, row);
    else if (picked == ID_RECORDINGS) openPage(Kind::Recordings, {}, entity->release().id);
}

// ── Recordings ───────────────────────────────────────────────────────────────

RecordingsCatalogueView::RecordingsCatalogueView(SPElement* parent, Database* db,
                                                 service::Executor background, service::Executor ui)
    : CatalogueView(parent, db, std::move(background), std::move(ui), Kind::Recordings, "Recordings",
                    {MusicColumn::Name, MusicColumn::Artists, MusicColumn::Isrc, MusicColumn::Saved,
                     MusicColumn::Duration}) {}

void RecordingsCatalogueView::show(const CatalogueResults& results, MusicEntityDataSource& source) {
    std::vector<std::shared_ptr<const CatalogueRecordingEntity>> rows;
    if (!results.recordings.empty() && m_db) {
        const MusicEntityRepository library(*m_db);
        for (const auto& recording : results.recordings)
            rows.push_back(std::make_shared<CatalogueRecordingEntity>(recording,
                                                                      libraryState(library, recording)));
    }
    source.setEntities(rows);
}

void RecordingsCatalogueView::onActivate(Page& page, int row) {
    playFrom(page, row);
}

void RecordingsCatalogueView::onContextMenu(Page& page, int row) {
    // Holding the entity keeps it alive when refresh() replaces the rows.
    const auto entity = page.source->rowAs<CatalogueRecordingEntity>(row);
    if (!entity || !m_db) return;
    enum { ID_PLAY = 10720, ID_PLAY_WITH, ID_SAVE, ID_UNSAVE };
    platform::MenuItems items = {{ID_PLAY, "Play"}};
    if (!entity->isrc().empty()) items.push_back({ID_PLAY_WITH, "Play with..."});
    items.push_back({0, ""});
    if (entity->saved()) items.push_back({ID_UNSAVE, "Remove from Library"});
    else items.push_back({ID_SAVE, "Save to Library"});

    switch (platform::showPopupMenu(items)) {
    case ID_PLAY:
        playFrom(page, row);
        break;
    case ID_PLAY_WITH:
        playFrom(page, row, true);
        break;
    case ID_SAVE:
        saveToLibrary(*m_db, entity->recording());
        refresh();
        break;
    case ID_UNSAVE:
        removeFromLibrary(*m_db, entity->recording());
        refresh();
        break;
    default:
        break;
    }
}

} // namespace catalogue
} // namespace app
} // namespace space

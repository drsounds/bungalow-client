#include "app/catalogue/ReleaseView.h"

#include "app/catalogue/EntityStore.h"
#include "app/library/MusicEditActions.h"
#include "app/library/MusicEntityRepository.h"

#include "SPTabBarElement.h"
#include "SPTableElement.h"
#include "SPTextElement.h"

#include "BungalowApp.h"
#include "Database.h"
#include "PlatformUi.h"

#include <algorithm>
#include <map>

namespace space {
namespace app {
namespace catalogue {

ReleaseView::ReleaseView(SPElement* parent, Database* db, service::Executor background, service::Executor ui,
                         std::function<std::vector<service::MusicCatalogueService*>()> catalogues)
    : ReleaseTableView(parent, db, "Release", "bungalow:upc"),
      m_background(std::move(background)),
      m_ui(std::move(ui)),
      m_catalogues(std::move(catalogues)) {
    releases().setCardWhenOpen(true);
    this->tabBar->addToolButton("add", "+");
    this->tabBar->addToolButton("edit", "Edit");
    this->tabBar->addToolButton("delete", "Delete");
}

ReleaseView::~ReleaseView() {
    m_latest->store(0);
}

bool ReleaseView::acceptsUri(const std::string& uri) {
    return !upcFromUri(uri).empty();
}

void ReleaseView::navigate(const std::string& uri) {
    m_upc = upcFromUri(uri);
    m_pending = 0;
    m_latest->store(++m_sequence); // abandons the previous release's answers
    m_errors.clear();
    setTabBaseUri("bungalow:upc:" + m_upc);
    fetch();
    MusicBrowseView::navigate(uri);
}

void ReleaseView::fetch() {
    // The library's own keys mean nothing to a catalogue.
    if (m_upc.rfind("local:", 0) == 0) return;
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
            ui([this, sequence, latest, answer, upc] {
                // Stored even when the view has moved on: the answer is still true of the release.
                EntityStore::instance().storeRelease(links::releaseUri(upc), *answer);
                // Checked on the UI thread, where the view lives and dies.
                if (latest->load() != sequence) return;
                if (!answer->error.empty()) reportError(answer->sourceName + ": " + answer->error);
                if (m_pending > 0) --m_pending;
                refresh();
                if (m_pending == 0 && !m_found && m_errors.empty()) reportError("No release with UPC " + m_upc + " was found");
            });
        });
    }
}

void ReleaseView::reload() {
    std::vector<SourceRelease> sources;
    sources.push_back(libraryRelease(MusicEntityRepository(*m_db), m_upc));
    // Whatever is known of the release by now: what a list said of it until the catalogues answer.
    const auto known = EntityStore::instance().release(links::releaseUri(m_upc));
    sources.insert(sources.end(), known.begin(), known.end());
    const auto release = std::make_shared<AssembledRelease>(assembleRelease(m_upc, std::move(sources)));

    showReleases({release});
    m_found = !release->empty();

    std::vector<SPTabTitlePart> title;
    for (const auto& artist : links::creditLinks(release->artist)) {
        if (!title.empty()) title.push_back({", ", ""});
        title.push_back({artist.name, artist.uri});
    }
    if (!release->title.empty()) {
        if (!title.empty()) title.push_back({" > ", ""});
        title.push_back({release->title, ""});
    }
    setViewTitle(std::move(title));
    this->pack();
}

void ReleaseView::reportError(const std::string& error) {
    m_errors += (m_errors.empty() ? "" : "; ") + error;
    if (auto* app = BungalowApp::current()) app->showError(m_errors);
}

void ReleaseView::onToolButton(const std::string& id) {
    if (m_db->getRelease(m_upc).upc.empty()) return; // only the library's releases are edited
    if (id == "add") {
        if (views::edit::addTrackToRelease(*m_db, m_upc)) refresh();
    } else if (id == "edit") {
        if (!views::edit::release(*m_db, m_upc).empty()) refresh();
    } else if (id == "delete") {
        if (platform::showConfirmDialog("Confirm Delete", "Delete this release? Its recordings stay in the library "
                                                          "without a release.")) {
            m_db->deleteRelease(m_upc);
            open("bungalow:library:releases");
        }
    }
}

} // namespace catalogue
} // namespace app
} // namespace space

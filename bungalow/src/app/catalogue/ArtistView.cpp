#include "app/catalogue/ArtistView.h"

#include "app/catalogue/EntityStore.h"
#include "app/library/MusicEditActions.h"
#include "app/library/MusicEntityRepository.h"
#include "search/SearchGrouping.h"

#include "SPTabBarElement.h"
#include "SPTableElement.h"
#include "SPTextElement.h"

#include "BungalowApp.h"
#include "Database.h"
#include "PlatformUi.h"

#include <algorithm>
#include <exception>

namespace space {
namespace app {
namespace catalogue {

namespace {

std::string storeUri(const ArtistRef& artist) {
    switch (artist.kind) {
        case ArtistRef::Isni: return "musik:isni:" + artist.value;
        case ArtistRef::Mbid: return "musik:mbid:" + artist.value;
        case ArtistRef::Name: return "musik:artist:" + links::percentEncode(artist.value);
    }
    return "";
}

} // namespace

ArtistView::ArtistView(SPElement* parent, Database* db, service::Executor background, service::Executor ui,
                       std::function<std::vector<service::MusicCatalogueService*>()> catalogues)
    : ReleaseTableView(parent, db, "Releases", "bungalow:isni", true),
      m_background(std::move(background)),
      m_ui(std::move(ui)),
      m_catalogues(std::move(catalogues)) {
    this->tabBar->addToolButton("edit", "Edit");
    this->tabBar->addToolButton("delete", "Delete");
}

ArtistView::~ArtistView() {
    m_latest->store(0);
}

bool ArtistView::acceptsUri(const std::string& uri) {
    return artistFromUri(uri).has_value();
}

void ArtistView::navigate(const std::string& uri) {
    const auto artist = artistFromUri(uri);
    if (!artist) return;
    m_artist = *artist;
    m_asked.clear();
    m_requested.clear();
    m_fetched.clear();
    m_failed.clear();
    m_shown.clear();
    m_refreshed = 0;
    m_latest->store(++m_sequence); // abandons the previous artist's answers
    m_answered.clear();
    m_errors.clear();
    for (SPTab* tab : this->tabBar->getTabs()) tab->uri = uri;

    // What the library calls the artist decides how the catalogues are asked.
    m_isni.clear();
    m_name.clear();
    {
        const MusicEntityRepository library(*m_db);
        if (m_artist.kind == ArtistRef::Isni) {
            if (const auto found = library.artist(m_artist.value)) {
                m_isni = found->id();
                m_name = found->name();
            }
        } else if (m_artist.kind == ArtistRef::Name) {
            const std::string wanted = search::normalizeName(m_artist.value);
            for (const auto& candidate : library.artists())
                if (search::normalizeName(candidate->name()) == wanted) {
                    m_isni = candidate->id();
                    m_name = candidate->name();
                    break;
                }
        }
    }
    // Releases already known to credit the name stand in for the catalogues until they answer.
    m_preliminary = EntityStore::instance().releasesByCredit(m_artist.kind == ArtistRef::Name ? m_artist.value
                                                                                             : m_name);
    fetch();
    requestTracklists(); // for the releases already known but not their tracks
    MusicBrowseView::navigate(uri);
}

std::vector<ArtistSource> ArtistView::sources() const {
    std::vector<ArtistSource> sources{librarySource()};
    const auto stored = EntityStore::instance().artist(storeUri(m_artist));
    sources.insert(sources.end(), stored.begin(), stored.end());
    for (const auto& early : m_preliminary) {
        const bool known = m_answered.count(early.sourceId) ||
                           std::any_of(stored.begin(), stored.end(),
                                       [&](const ArtistSource& s) { return s.sourceId == early.sourceId; });
        if (!known) sources.push_back(early);
    }
    return sources;
}

ArtistSource ArtistView::librarySource() const {
    ArtistSource source;
    source.sourceId = "library";
    source.sourceName = "Library";
    source.library = true;
    if (m_isni.empty()) return source;
    const MusicEntityRepository library(*m_db);
    const auto artist = library.artist(m_isni);
    if (!artist) return source;
    source.found = true;
    source.artistName = artist->name();
    source.isni = artist->id();
    for (const auto& release : library.releasesForArtist(m_isni))
        source.releases.push_back(libraryRelease(library, release->id()));
    return source;
}

void ArtistView::fetch() {
    const auto catalogues = m_catalogues ? m_catalogues() : std::vector<service::MusicCatalogueService*>();
    const std::uint64_t sequence = m_sequence;
    const ArtistRef artist = m_artist;
    // A key the library made up is nothing a catalogue knows; its name is.
    const std::string isni = m_isni.rfind("local:", 0) == 0 ? "" : m_isni;
    const std::string name = m_name;
    for (auto* catalogue : catalogues) {
        m_asked[catalogue->getId()] = catalogue;
        const auto latest = m_latest;
        const service::Executor ui = m_ui;
        // A task each, so one catalogue's releases show without waiting for the rest.
        m_background([this, catalogue, sequence, latest, ui, artist, name, isni] {
            if (latest->load() != sequence) return;
            auto answer = std::make_shared<ArtistSource>(
                fetchArtistSource(*catalogue, artist, name, isni, kReleaseLimit));
            ui([this, sequence, latest, answer, artist] {
                // Stored even when the view has moved on; a failed refresh changes nothing there.
                EntityStore::instance().storeArtist(storeUri(artist), *answer);
                // Checked on the UI thread, where the view lives and dies.
                if (latest->load() != sequence) return;
                if (answer->error.empty()) m_answered.insert(answer->sourceId);
                else {
                    m_failed.insert(answer->sourceId);
                    reportError(answer->sourceName + ": " + answer->error);
                }
                requestTracklists();
                refresh();
            });
        });
    }
}

void ArtistView::requestTracklists() {
    const std::uint64_t sequence = m_sequence;
    const std::vector<ReleaseGroup> groups = groupReleases(sources());
    // The releases that can't show yet come first; the rest is only asked for again, up to a limit.
    for (const bool refreshing : {false, true}) {
        for (const auto& group : groups) {
            for (const auto& copy : group.copies) {
                const std::string key = trackKey(copy);
                if (copy.library || copy.releaseId.empty() || m_requested.count(key)) continue;
                if (copy.tracks.empty() == refreshing) continue;
                if (refreshing && m_refreshed >= kMaxTracklists) return;
                const auto asked = m_asked.find(copy.sourceId);
                if (asked == m_asked.end()) continue;
                m_requested.insert(key);
                if (refreshing) ++m_refreshed;
                auto* catalogue = asked->second;
                const auto latest = m_latest;
                const service::Executor ui = m_ui;
                m_background([this, catalogue, copy, key, sequence, latest, ui] {
                    if (latest->load() != sequence) return;
                    auto fetched = std::make_shared<SourceRelease>(copy);
                    try {
                        fetchTracks(*catalogue, *fetched);
                    } catch (const std::exception&) {
                        fetched->tracks.clear(); // the release goes without this copy's tracks
                    }
                    ui([this, key, sequence, latest, fetched] {
                        // A failed request has no tracks, which keeps those known before.
                        EntityStore::instance().storeListedRelease(*fetched);
                        if (latest->load() != sequence) return;
                        m_fetched[key] = fetched->tracks;
                        refresh();
                    });
                });
            }
        }
    }
}

std::string ArtistView::name(const std::vector<ArtistSource>& sources) const {
    for (const auto& source : sources)
        if (!source.artistName.empty()) return source.artistName;
    if (m_artist.kind == ArtistRef::Name) return m_artist.value;
    for (const auto& source : sources)
        for (const auto& release : source.releases)
            if (!release.artist.empty()) return release.artist;
    return ""; // an identifier isn't a name
}

void ArtistView::reportError(const std::string& error) {
    m_errors += (m_errors.empty() ? "" : "; ") + error;
    if (auto* app = BungalowApp::current()) app->showError(m_errors);
}

void ArtistView::reload() {
    const std::vector<ArtistSource> known = sources();
    std::set<std::string> askable;
    for (const auto& asked : m_asked) askable.insert(asked.first);
    // A catalogue has listed its releases when it answers, or did on an earlier visit.
    const bool allListed = std::all_of(askable.begin(), askable.end(), [&](const std::string& id) {
        return m_answered.count(id) || m_failed.count(id) ||
               std::any_of(known.begin(), known.end(), [&](const ArtistSource& source) {
                   // The preliminary stand-ins have no artist id.
                   return source.sourceId == id && !source.artistId.empty();
               });
    });
    std::vector<std::shared_ptr<const AssembledRelease>> blocks;
    for (const auto& group : groupReleases(known)) {
        auto release = completeRelease(group, m_fetched, askable, allListed, m_shown.count(group.key) > 0);
        if (!release) continue;
        m_shown.insert(group.key);
        blocks.push_back(std::make_shared<AssembledRelease>(std::move(*release)));
    }
    const bool loading = !allListed || std::any_of(m_requested.begin(), m_requested.end(),
                                                   [&](const std::string& key) { return !m_fetched.count(key); });
    const bool waiting = blocks.empty() && loading;
    page().status->setInnerText(waiting ? "Loading releases\xE2\x80\xA6" : "");
    page().status->setHeight(waiting ? 28 : 0);
    showReleases(std::move(blocks));

    setViewTitle({{name(known), ""}});
    this->pack();
}

void ArtistView::onToolButton(const std::string& id) {
    if (m_isni.empty()) return; // only the library's artists are edited
    if (id == "edit") {
        if (!views::edit::artist(*m_db, m_isni).empty()) refresh();
    } else if (id == "delete") {
        Database::ArtistRecord artist = m_db->getArtist(m_isni);
        if (!artist.isni.empty() &&
            platform::showConfirmDialog("Confirm Delete", "Delete the artist \"" + artist.name +
                                                          "\"? Their credits are removed; recordings and releases stay.")) {
            m_db->deleteArtist(m_isni);
            open("bungalow:library:artists");
        }
    }
}

} // namespace catalogue
} // namespace app
} // namespace space

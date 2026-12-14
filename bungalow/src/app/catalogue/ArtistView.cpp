#include "app/catalogue/ArtistView.h"

#include "app/catalogue/EntityStore.h"
#include "app/library/MusicEditActions.h"
#include "app/library/MusicEntityRepository.h"
#include "search/SearchGrouping.h"

#include "SPTabBarElement.h"
#include "SPTableElement.h"
#include "SPTextElement.h"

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
    : ReleaseTableView(parent, db, "Releases", "bungalow:isni"),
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
    m_pending = 0;
    m_pendingTracklists = 0;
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
    m_pending = catalogues.size();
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
                else m_errors.push_back(answer->sourceName + ": " + answer->error);
                if (m_pending > 0) --m_pending;
                requestTracklists();
                refresh();
            });
        });
    }
}

void ArtistView::requestTracklists() {
    const std::uint64_t sequence = m_sequence;
    for (const auto& group : groupReleases(sources())) {
        for (const auto& copy : group.copies) {
            const std::string key = trackKey(copy);
            if (copy.library || copy.releaseId.empty() || m_requested.count(key)) continue;
            if (static_cast<int>(m_requested.size()) >= kMaxTracklists) return;
            const auto asked = m_asked.find(copy.sourceId);
            if (asked == m_asked.end()) continue;
            m_requested.insert(key);
            ++m_pendingTracklists;
            auto* catalogue = asked->second;
            const auto latest = m_latest;
            const service::Executor ui = m_ui;
            m_background([this, catalogue, copy, sequence, latest, ui] {
                if (latest->load() != sequence) return;
                auto fetched = std::make_shared<SourceRelease>(copy);
                try {
                    fetchTracks(*catalogue, *fetched);
                } catch (const std::exception&) {
                    fetched->tracks.clear(); // the release shows without tracks
                }
                ui([this, sequence, latest, fetched] {
                    // A failed request has no tracks, which keeps those known before.
                    EntityStore::instance().storeListedRelease(*fetched);
                    if (latest->load() != sequence) return;
                    if (m_pendingTracklists > 0) --m_pendingTracklists;
                    refresh();
                });
            });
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
    return m_artist.value;
}

void ArtistView::reload() {
    const std::vector<ArtistSource> known = sources();
    std::vector<std::shared_ptr<const AssembledRelease>> blocks;
    for (const auto& group : groupReleases(known))
        blocks.push_back(std::make_shared<AssembledRelease>(assembleGroup(group, {})));
    showReleases(std::move(blocks));

    page().status->setInnerText(status(name(known)));
    this->pack();
}

std::string ArtistView::status(const std::string& name) const {
    std::string line = name;
    if (m_pending > 0) return line + " - asking " + std::to_string(m_pending) + " catalogue(s)...";
    if (m_pendingTracklists > 0) return line + " - loading " + std::to_string(m_pendingTracklists) + " tracklist(s)...";
    if (!m_errors.empty()) return line + " - " + m_errors.front();
    return line;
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

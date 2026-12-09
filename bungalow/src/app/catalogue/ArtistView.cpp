#include "app/catalogue/ArtistView.h"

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
    m_answers.clear();
    m_asked.clear();
    m_tracklists.clear();
    m_requested.clear();
    m_pending = 0;
    m_pendingTracklists = 0;
    m_latest->store(++m_sequence); // abandons the previous artist's answers
    releases().setReleases({});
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
    fetch();
    MusicBrowseView::navigate(uri);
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
            ui([this, sequence, latest, answer] {
                // Checked on the UI thread, where the view lives and dies.
                if (latest->load() != sequence) return;
                m_answers.push_back(std::move(*answer));
                if (m_pending > 0) --m_pending;
                requestTracklists();
                refresh();
            });
        });
    }
}

void ArtistView::requestTracklists() {
    std::vector<ArtistSource> sources = m_answers;
    sources.push_back(librarySource());
    const std::uint64_t sequence = m_sequence;
    for (const auto& group : groupReleases(sources)) {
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
            m_background([this, catalogue, copy, key, sequence, latest, ui] {
                if (latest->load() != sequence) return;
                auto fetched = std::make_shared<SourceRelease>(copy);
                try {
                    fetchTracks(*catalogue, *fetched);
                } catch (const std::exception&) {
                    fetched->tracks.clear(); // the release shows without tracks
                }
                ui([this, sequence, latest, key, fetched] {
                    if (latest->load() != sequence) return;
                    m_tracklists[key] = std::move(fetched->tracks);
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
    std::vector<ArtistSource> sources;
    sources.push_back(librarySource());
    sources.insert(sources.end(), m_answers.begin(), m_answers.end());

    const auto tracks = [this](const std::string& key) -> const std::vector<SourceTrack>* {
        const auto found = m_tracklists.find(key);
        return found == m_tracklists.end() ? nullptr : &found->second;
    };
    std::vector<std::shared_ptr<const AssembledRelease>> blocks;
    for (const auto& group : groupReleases(sources))
        blocks.push_back(std::make_shared<AssembledRelease>(assembleGroup(group, tracks)));
    showReleases(std::move(blocks));

    page().status->setInnerText(status(name(sources)));
    this->pack();
}

std::string ArtistView::status(const std::string& name) const {
    std::string line = name;
    if (m_pending > 0) return line + " - asking " + std::to_string(m_pending) + " catalogue(s)...";
    if (m_pendingTracklists > 0) return line + " - loading " + std::to_string(m_pendingTracklists) + " tracklist(s)...";
    for (const auto& answer : m_answers)
        if (!answer.error.empty()) return line + " - " + answer.sourceName + ": " + answer.error;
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

#pragma once

#include "app/catalogue/ArtistAssembly.h"
#include "app/catalogue/ReleaseTableView.h"
#include "service/BackgroundWorker.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// An artist's page: bungalow:isni:<isni> (also musik:isni:), bungalow:mbid:<id> (a MusicBrainz id)
/// and bungalow:artist:<name> (percent-encoded). Every release of the artist the library and the
/// installed catalogues know, the same release on several sources grouped into one (by UPC, or by
/// title), each laid out as in the release view: a heading with its cover and its tracks, opening to
/// the sources' copies. The artist's names in the app link here.
///
/// A release shows once all its tracks are in (completeRelease), so what the EntityStore already
/// knows shows at once. The catalogues are stored there as they answer on the background executor,
/// and their tracklists, a request each, follow: first those of the releases without tracks, newest
/// first, then up to kMaxTracklists of the known ones again.
class ArtistView final : public ReleaseTableView {
public:
    ArtistView(SPElement* parent, Database* db, service::Executor background, service::Executor ui,
               std::function<std::vector<service::MusicCatalogueService*>()> catalogues);
    ~ArtistView() override;

    bool acceptsUri(const std::string& uri) override;
    void navigate(const std::string& uri) override;
    std::string getType() override { return "artistview"; }

    /// Catalogue releases whose known tracks are asked for again.
    static constexpr int kMaxTracklists = 40;
    /// Releases asked of each catalogue.
    static constexpr int kReleaseLimit = 100;

protected:
    void reload() override;
    void onToolButton(const std::string& id) override;
    bool linksToReleases() const override { return true; }

private:
    void fetch();
    void requestTracklists();
    ArtistSource librarySource() const;
    std::vector<ArtistSource> sources() const; ///< the library, then what is known of the catalogues
    std::string name(const std::vector<ArtistSource>& sources) const;
    void reportError(const std::string& error);

    service::Executor m_background;
    service::Executor m_ui;
    std::function<std::vector<service::MusicCatalogueService*>()> m_catalogues;

    ArtistRef m_artist;
    std::string m_isni;                     ///< the library's key of the artist, "" when it has none
    std::string m_name;                     ///< the library's name for the artist
    std::vector<ArtistSource> m_preliminary; ///< stored releases crediting the name
    std::set<std::string> m_answered;       ///< the catalogues that have answered, by source id
    std::string m_errors;                   ///< "<source>: <error>; ..." of those that couldn't be asked
    std::map<std::string, service::MusicCatalogueService*> m_asked; ///< by source id
    std::set<std::string> m_requested;      ///< the tracklists asked for
    Tracklists m_fetched;                   ///< those that have come back
    std::set<std::string> m_failed;         ///< the catalogues that couldn't list the releases, by source id
    std::set<std::string> m_shown;          ///< keys of the release groups shown
    int m_refreshed = 0;                    ///< known tracklists asked for again
    // The number of the newest navigation; 0 once the view is gone.
    std::shared_ptr<std::atomic<std::uint64_t>> m_latest = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::uint64_t m_sequence = 0;
};

} // namespace catalogue
} // namespace app
} // namespace space

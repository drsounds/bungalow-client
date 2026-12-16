#pragma once

#include "app/catalogue/ReleaseAssembly.h"

#include <functional>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// Who an artist page is about.
struct ArtistRef {
    enum Kind {
        Isni,   ///< musik:isni:<isni> (or the library's own key for an artist without one)
        Mbid,   ///< musik:mbid:<id> / musik:musicbrainz:<id>: a MusicBrainz id
        Name    ///< musik:artist:<percent-encoded name>
    };
    Kind kind = Name;
    std::string value;   ///< the ISNI, the id, or the decoded name

    bool operator==(const ArtistRef& other) const { return kind == other.kind && value == other.value; }
};

/// The artist a bungalow:/musik: uri names. A name uri is only an artist page when it names just the
/// artist: the RFC-0002 song refs (musik:artist:<a>:release:<r>...) and numeric ids (the entity
/// resolver's bungalow:artist:<n>) are not.
std::optional<ArtistRef> artistFromUri(const std::string& uri);

/// What one source knows of the artist: the library, or an installed catalogue.
struct ArtistSource {
    std::string sourceId;
    std::string sourceName;
    bool        library = false;
    bool        found = false;       ///< the source knows the artist
    std::string error;               ///< why it couldn't be asked, "" when it could
    std::string artistName;
    std::string isni;
    std::string artistId;            ///< the catalogue's own id of the artist
    std::vector<SourceRelease> releases;   ///< their releases; tracks only for the library's
};

/// The same release as several sources have it: one copy per source, the library's first.
struct ReleaseGroup {
    std::string key;                       ///< what the copies share, for telling groups apart
    std::string title;
    std::string upc;                       ///< the first copy's that has one
    std::string releaseDate;
    std::vector<SourceRelease> copies;
};

/// Puts together the releases the sources list: copies with the same UPC, or the same title and
/// version, are one release, each source's first copy counting. Newest releases first, those
/// without a date last.
std::vector<ReleaseGroup> groupReleases(const std::vector<ArtistSource>& sources);

/// The release as the sources' copies tell it. @p tracks gives a catalogue copy's tracks, by
/// "<source id>|<release id>"; a copy it doesn't hold has none.
AssembledRelease assembleGroup(const ReleaseGroup& group,
                               const std::function<const std::vector<SourceTrack>*(const std::string&)>& tracks);

/// The key a catalogue copy's tracks are kept under.
std::string trackKey(const SourceRelease& copy);

/// The tracklists that have come back, by trackKey(); empty for one that couldn't be had.
using Tracklists = std::map<std::string, std::vector<SourceTrack>>;

/// The release as a list shows it: assembled from the copies that have tracks, or nothing while
/// there is more to come or when no copy has any. A copy without tracks is waited for when its
/// source is one of @p askable and its tracklist isn't in @p fetched. A release the library has
/// also waits until @p allListed says every catalogue has listed its releases, as the library may
/// hold only some of the tracks. A release already @p shown waits for nothing, so it stays.
std::optional<AssembledRelease> completeRelease(const ReleaseGroup& group, const Tracklists& fetched,
                                                const std::set<std::string>& askable, bool allListed, bool shown);

/// Asks @p catalogue for the artist and their releases, up to @p limit. Blocks. A catalogue that can't
/// be asked reports why. A known name or ISNI (from the library) is asked by when the uri gives none.
ArtistSource fetchArtistSource(service::MusicCatalogueService& catalogue, const ArtistRef& artist,
                               const std::string& knownName, const std::string& knownIsni, int limit);

} // namespace catalogue
} // namespace app
} // namespace space

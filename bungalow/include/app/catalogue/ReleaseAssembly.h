#pragma once

#include "service/MusicCatalogueService.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// The UPC of "bungalow:upc:<code>" or "musik:upc:<code>" ("" for any other uri).
std::string upcFromUri(const std::string& uri);

/// One track as one source lists it.
struct SourceTrack {
    service::MusicCatalogueService::Recording recording;
    int          number = 0;    ///< position on the source's release, 0 when it doesn't say
    std::int64_t trackId = 0;   ///< the library track, for the library's own tracks
    std::string  playUri;       ///< that track's local file
    bool         saved = false;
};

/// What one source knows of the release: the library, or an installed catalogue.
struct SourceRelease {
    std::string sourceId;
    std::string sourceName;
    bool        library = false;
    bool        found = false;       ///< the source has the release
    std::string error;               ///< why it couldn't be asked, "" when it could
    std::string releaseId;           ///< the source's own id of the release
    std::string upc;                 ///< "" when the source doesn't say
    std::string title;
    std::string artist;
    std::string releaseDate;
    std::string coverArt;            ///< a picture of the cover, "" for none
    std::vector<SourceTrack> tracks; ///< in the source's order
};

/// A source's copy of a track.
struct TrackVersion {
    std::size_t source = 0;          ///< index into AssembledRelease::sources
    SourceTrack track;
};

/// One song of the release, with the copies the sources have of it.
struct AssembledTrack {
    int number = 0;                       ///< position in the assembled release, from 1
    std::vector<TrackVersion> versions;   ///< library first, then in source order; never empty

    const TrackVersion& primary() const { return versions.front(); }
    /// The copy of source @p source, or nullptr when it hasn't got the track.
    const TrackVersion* on(std::size_t source) const;
    std::string title() const;
    std::string artist() const;
    std::string isrc() const;
    int durationMs() const;
};

/// A release put together from everything the sources say of it.
struct AssembledRelease {
    std::string upc;
    std::string title;
    std::string artist;
    std::string releaseDate;
    std::vector<SourceRelease> sources;   ///< the ones that have the release, library first
    std::vector<std::string>   failures;  ///< "<source>: <error>" for the sources that couldn't be asked
    std::vector<AssembledTrack> tracks;

    bool empty() const { return sources.empty(); }
    /// Source @p source's cover, or when it has none the first one any source has.
    std::string coverArt(std::size_t source) const;
};

/// Whether two sources' copies are the same recording: the same ISRC, or when
/// either has none the same title, version and artists (an artist a source
/// leaves out matches any).
bool sameTrack(const SourceTrack& a, const SourceTrack& b);

/// Merges the sources' views of release @p upc. Tracks that are the same
/// recording become one entry holding every source's copy; each source's copy
/// counts once. Entries keep the order of the first source that lists them,
/// tracks only a later source has going by their position. Sources without the
/// release are left out (or reported in failures); the metadata is the first
/// source's that has it.
AssembledRelease assembleRelease(const std::string& upc, std::vector<SourceRelease> sources);

/// Asks @p catalogue for release @p upc and its recordings. A catalogue that
/// doesn't have it gives found = false; one that can't be asked (offline, ...)
/// gives its error. Blocks.
SourceRelease fetchSourceRelease(service::MusicCatalogueService& catalogue, const std::string& upc);

/// Fills @p release's tracks from catalogue @p catalogue (by the release's own id). Blocks; throws
/// what the catalogue throws.
void fetchTracks(service::MusicCatalogueService& catalogue, SourceRelease& release);

/// "01", "02", … for display.
std::string formatTrackNumber(int number);

} // namespace catalogue
} // namespace app
} // namespace space

#pragma once

#include "app/catalogue/ArtistAssembly.h"
#include "app/catalogue/CatalogueUri.h"
#include "app/catalogue/ReleaseAssembly.h"

#include <cstdint>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// The one spelling of an entity's URI, which the store keys it by: musik: for bungalow:, no tab
/// hash or query, and the global identifier in one form (a UPC as digits, an EAN-13 with a leading
/// zero as its UPC-A; ISRC, ISWC and ISNI without separators; an artist's name as it is compared).
/// Keys that aren't identifiers, such as the library's "local:" ones, are left as they are.
std::string normalizeUri(const std::string& uri);

/// What the catalogues have said, normalized: each release, recording and artist is held once,
/// under its global identifier (musik:upc:, musik:isrc:, musik:isni:) or, without one, under the
/// source's own id (musik:source:...). Releases refer to their recordings, artists' listings to
/// releases and catalogue pages to any of them, so what one page learns every other page shows.
///
/// Whatever a list mentions is stored as a preliminary load of that entity: a view opening it shows
/// that at once, then stores the full answer over it. A partial copy never erases what is known.
///
/// The library is not copied here: its database is read directly and is the truth for what it holds.
///
/// Thread safe. Held in memory and, once open() has been given a file, saved to it (a .bnk file) so
/// the next run starts with it too. A file that can't be read, or is of another version, is the same
/// as no file. Each kind of entity is capped, the least recently stored going first.
class EntityStore {
public:
    static constexpr std::size_t kMaxReleases = 4000;
    static constexpr std::size_t kMaxRecordings = 20000;
    static constexpr std::size_t kMaxArtists = 4000;
    static constexpr std::size_t kMaxListings = 256;
    static constexpr std::size_t kMaxPages = 256;

    /// The store the views share.
    static EntityStore& instance();

    /// Loads @p path and saves there from now on. Entities already stored stay.
    void open(const std::string& path);
    /// Forgets everything, and the file's too when there is one.
    void clear();

    // ── Releases ──────────────────────────────────────────────────────────

    /// A copy of a release as a list (or a tracklist request) told it: stored under its UPC, or
    /// under the source's id of it.
    void storeListedRelease(const SourceRelease& copy);
    /// What a source answered when asked for release @p uri itself. Not found drops what an earlier
    /// such answer said; an answer with an error changes nothing.
    void storeRelease(const std::string& uri, const SourceRelease& answer);
    /// What is known of release @p uri: one copy per source, with the tracks when they are known.
    std::vector<SourceRelease> release(const std::string& uri) const;
    /// Source @p sourceId's release with its own id @p releaseId.
    std::optional<SourceRelease> releaseById(const std::string& sourceId, const std::string& releaseId) const;

    // ── Recordings ────────────────────────────────────────────────────────

    /// What is known of recording @p uri: one copy per source.
    std::vector<service::MusicCatalogueService::Recording> recording(const std::string& uri) const;

    // ── Artists ───────────────────────────────────────────────────────────

    /// A source's answer about artist @p uri and their releases, which are stored as releases.
    /// An answer with an error changes nothing.
    void storeArtist(const std::string& uri, const ArtistSource& answer);
    /// The sources' answers about artist @p uri, with all that is now known of the releases.
    std::vector<ArtistSource> artist(const std::string& uri) const;
    /// A preliminary answer for an artist not asked about yet: the stored releases crediting @p name.
    std::vector<ArtistSource> releasesByCredit(const std::string& name) const;

    // ── Catalogue pages ───────────────────────────────────────────────────

    /// What page @p key of catalogue @p sourceId lists; the entries are stored as entities.
    void storePage(const std::string& key, const std::string& sourceId, const std::string& sourceName,
                   const CatalogueResults& results);
    std::optional<CatalogueResults> page(const std::string& key) const;

    /// The number of entities and pages held.
    std::size_t size() const;

private:
    using Artist = service::MusicCatalogueService::Artist;
    using Release = service::MusicCatalogueService::Release;
    using Recording = service::MusicCatalogueService::Recording;

    /// Which source's copy of which entity: a reference from one entity to another.
    struct Ref {
        std::string key;       ///< the entity's
        std::string sourceId;
        std::string id;        ///< tells the source's copies of the entity apart
        int number = 0;        ///< a track's position
    };
    struct ReleaseCopy {
        std::string sourceId;
        std::string sourceName;
        Release data;
        bool listed = false;   ///< a list mentioned it
        bool direct = false;   ///< the source gave it when asked for this release
        std::vector<Ref> tracks;
    };
    struct RecordingCopy {
        std::string sourceId;
        Recording data;
    };
    struct ArtistCopy {
        std::string sourceId;
        Artist data;
    };
    struct Listing {           ///< one source's releases of an artist
        std::string sourceId;
        std::string sourceName;
        bool found = false;
        std::string artistName;
        std::string isni;
        std::string artistId;
        std::vector<Ref> releases;
    };
    struct Page {
        std::vector<Ref> artists, releases, recordings;
    };
    template <class T> struct Slot {
        T value;
        std::uint64_t stamp = 0; ///< orders entities by when they were stored
    };
    template <class T> using Table = std::map<std::string, Slot<T>>;

    // All of these expect the mutex to be held.
    template <class T> T& touch(Table<T>& table, const std::string& key);
    template <class T> void trim(Table<T>& table, std::size_t limit);
    Ref putRelease(const std::string& key, const SourceRelease& copy, bool direct);
    Ref putRecording(const std::string& sourceId, const Recording& recording, const std::string& fallbackKey);
    Ref putArtist(const std::string& sourceId, const Artist& artist);
    SourceRelease toSource(const ReleaseCopy& copy) const;
    const Recording* find(const Ref& ref) const;
    void commit();             ///< trims the tables and saves

    std::string encode() const;
    void decode(const std::string& data);

    mutable std::mutex m_mutex;
    Table<std::vector<ReleaseCopy>> m_releases;
    Table<std::vector<RecordingCopy>> m_recordings;
    Table<std::vector<ArtistCopy>> m_artists;
    Table<std::vector<Listing>> m_listings;   ///< by artist URI
    Table<Page> m_pages;                      ///< by page URI
    std::uint64_t m_stamp = 0;
    std::string m_path;
};

} // namespace catalogue
} // namespace app
} // namespace space

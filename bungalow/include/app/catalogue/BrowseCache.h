#pragma once

#include "app/catalogue/ArtistAssembly.h"
#include "app/catalogue/CatalogueUri.h"
#include "app/catalogue/ReleaseAssembly.h"

#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// What an artist's page last showed: the catalogues' answers and the tracklists asked for.
struct CachedArtist {
    std::vector<ArtistSource> answers;
    std::map<std::string, std::vector<SourceTrack>> tracklists; ///< by trackKey()
};

/// What the catalogue views last fetched, kept so a page revisited shows it at once, stale, while
/// it is asked for again. Held in memory and, once open() has been given a file, saved to it (a
/// .bnk file) so the next run starts with it too. A file that can't be read, or is of another
/// version, is the same as no file. Keeps at most kMaxEntries, the least recently stored going first.
class BrowseCache {
public:
    static constexpr std::size_t kMaxEntries = 256;

    /// The cache the views share.
    static BrowseCache& instance();

    /// Loads @p path and saves there from now on. Entries already stored stay.
    void open(const std::string& path);
    /// Forgets everything, and the file's too when there is one.
    void clear();

    std::optional<CatalogueResults> page(const std::string& key) const;
    void storePage(const std::string& key, const CatalogueResults& results);

    std::optional<std::vector<SourceRelease>> release(const std::string& key) const;
    void storeRelease(const std::string& key, const std::vector<SourceRelease>& answers);

    std::optional<CachedArtist> artist(const std::string& key) const;
    void storeArtist(const std::string& key, const CachedArtist& artist);

    std::size_t size() const;

private:
    struct Entry {
        std::string blob;
        std::uint64_t stamp = 0; ///< orders entries by when they were stored
    };

    std::optional<std::string> find(const std::string& key) const;
    void put(const std::string& key, std::string blob);
    void save() const;

    mutable std::mutex m_mutex;
    std::map<std::string, Entry> m_entries;
    std::uint64_t m_stamp = 0;
    std::string m_path;
};

} // namespace catalogue
} // namespace app
} // namespace space

#pragma once

#include "search/EntityKind.h"
#include "service/MusicCatalogueService.h"

#include "SPBnkStore.h"

#include <mutex>
#include <optional>
#include <string>

namespace space {
namespace app {
namespace catalogue {

struct CatalogueResults;

/// musik:isni:<isni>, musik:upc:<upc> and musik:isrc:<isrc>; "" without the
/// identifier.
std::string artistUri(const std::string& isni);
std::string releaseUri(const std::string& upc);
std::string recordingUri(const std::string& isrc);

/// What a catalogue has told about one musik: URI.
struct EntityRecord {
    search::EntityKind kind = search::EntityKind::Other; // Artist, Release or Recording
    std::string uri;
    std::string name;
    std::string artists;     // credited artists, display form
    std::string releaseDate; // releases
    std::string identifier;  // the ISNI, UPC or ISRC the URI is made of
    int         durationMs = 0; // recordings
    std::string serviceId;   // the catalogue that told, and its id for the entity
    std::string catalogueId;
};

/// The global registry of musik: URI entities, filled from catalogue results,
/// so that a URI kept elsewhere (a playlist) can still be shown in full. It
/// persists as .bnk files.
///
/// Entities without a portable identifier have no musik: URI and are not kept.
/// Telling again about an entity updates it; what the new answer leaves out is
/// kept. Safe to call from several threads.
class EntityRegistry {
public:
    void setDirectory(const std::string& directory) { m_store.setDirectory(directory); }

    void record(const std::string& serviceId, const service::MusicCatalogueService::Artist& artist);
    void record(const std::string& serviceId, const service::MusicCatalogueService::Release& release);
    void record(const std::string& serviceId, const service::MusicCatalogueService::Recording& recording);
    void record(const std::string& serviceId, const CatalogueResults& results);

    std::optional<EntityRecord> find(const std::string& uri);

private:
    void merge(const EntityRecord& record);

    std::mutex m_mutex; // makes merge() one step
    SPBnkStore m_store;
};

} // namespace catalogue
} // namespace app
} // namespace space

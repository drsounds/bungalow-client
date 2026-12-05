#include "app/catalogue/EntityRegistry.h"

#include "app/catalogue/CatalogueUri.h"

namespace space {
namespace app {
namespace catalogue {
namespace {

using json = nlohmann::json;

std::string musikUri(const char* scheme, const std::string& identifier) {
    return identifier.empty() ? "" : std::string("musik:") + scheme + ":" + identifier;
}

const char* kindName(search::EntityKind kind) {
    switch (kind) {
        case search::EntityKind::Artist:    return "artist";
        case search::EntityKind::Release:   return "release";
        case search::EntityKind::Recording: return "recording";
        default:                            return "other";
    }
}

search::EntityKind kindNamed(const std::string& name) {
    if (name == "artist") return search::EntityKind::Artist;
    if (name == "release") return search::EntityKind::Release;
    if (name == "recording") return search::EntityKind::Recording;
    return search::EntityKind::Other;
}

// Only what is known, so that merging never blanks a field.
json toJson(const EntityRecord& record) {
    json out = {{"kind", kindName(record.kind)}};
    const auto add = [&out](const char* key, const std::string& value) {
        if (!value.empty()) out[key] = value;
    };
    add("name", record.name);
    add("artists", record.artists);
    add("releaseDate", record.releaseDate);
    add("identifier", record.identifier);
    add("serviceId", record.serviceId);
    add("catalogueId", record.catalogueId);
    if (record.durationMs > 0) out["durationMs"] = record.durationMs;
    return out;
}

} // namespace

std::string artistUri(const std::string& isni) { return musikUri("isni", isni); }
std::string releaseUri(const std::string& upc) { return musikUri("upc", upc); }
std::string recordingUri(const std::string& isrc) { return musikUri("isrc", isrc); }

void EntityRegistry::record(const std::string& serviceId,
                            const service::MusicCatalogueService::Artist& artist) {
    merge({search::EntityKind::Artist, artistUri(artist.isni), artist.name, {}, {}, artist.isni, 0,
           serviceId, artist.id});
}

void EntityRegistry::record(const std::string& serviceId,
                            const service::MusicCatalogueService::Release& release) {
    merge({search::EntityKind::Release, releaseUri(release.upc), release.title, release.artist,
           release.releaseDate, release.upc, 0, serviceId, release.id});
}

void EntityRegistry::record(const std::string& serviceId,
                            const service::MusicCatalogueService::Recording& recording) {
    merge({search::EntityKind::Recording, recordingUri(recording.isrc), recording.title, recording.artist,
           {}, recording.isrc, recording.durationMs, serviceId, recording.id});
}

void EntityRegistry::record(const std::string& serviceId, const CatalogueResults& results) {
    for (const auto& artist : results.artists) record(serviceId, artist);
    for (const auto& release : results.releases) record(serviceId, release);
    for (const auto& recording : results.recordings) record(serviceId, recording);
}

void EntityRegistry::merge(const EntityRecord& record) {
    if (record.uri.empty() || record.name.empty()) return;
    const std::lock_guard<std::mutex> lock(m_mutex);
    json merged = m_store.get(record.uri).value_or(json::object());
    if (!merged.is_object()) merged = json::object();
    merged.update(toJson(record));
    m_store.put(record.uri, merged);
}

std::optional<EntityRecord> EntityRegistry::find(const std::string& uri) {
    const auto stored = m_store.get(uri);
    if (!stored || !stored->is_object()) return std::nullopt;
    try {
        EntityRecord record;
        record.uri = uri;
        record.kind = kindNamed(stored->value("kind", ""));
        record.name = stored->value("name", "");
        record.artists = stored->value("artists", "");
        record.releaseDate = stored->value("releaseDate", "");
        record.identifier = stored->value("identifier", "");
        record.durationMs = stored->value("durationMs", 0);
        record.serviceId = stored->value("serviceId", "");
        record.catalogueId = stored->value("catalogueId", "");
        if (record.name.empty()) return std::nullopt;
        return record;
    } catch (const json::exception&) {
        return std::nullopt; // not what we write
    }
}

} // namespace catalogue
} // namespace app
} // namespace space

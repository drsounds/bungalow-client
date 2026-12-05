#include "app/catalogue/CatalogueCache.h"

namespace space {
namespace app {
namespace catalogue {
namespace {

using json = nlohmann::json;
using Catalogue = service::MusicCatalogueService;

std::string hitsKey(const std::string& serviceId, const std::string& query) {
    return "search:" + urlEncode(serviceId) + ":" + urlEncode(query);
}

json toJson(const Catalogue::Artist& a) {
    return {{"id", a.id}, {"isni", a.isni}, {"name", a.name}};
}

json toJson(const Catalogue::Release& r) {
    return {{"id", r.id},         {"upc", r.upc},
            {"title", r.title},   {"artist", r.artist},
            {"releaseDate", r.releaseDate}, {"coverArtUri", r.coverArtUri}};
}

json toJson(const Catalogue::Recording& r) {
    return {{"id", r.id},         {"isrc", r.isrc},
            {"title", r.title},   {"artist", r.artist},
            {"durationMs", r.durationMs},   {"artists", r.artists}};
}

template <class Entity>
json toArray(const std::vector<Entity>& entities) {
    json out = json::array();
    for (const auto& entity : entities) out.push_back(toJson(entity));
    return out;
}

} // namespace

void storePage(SPBnkStore& cache, const CatalogueUri& uri, const CatalogueResults& results) {
    cache.put(uri.toString(), {{"artists", toArray(results.artists)},
                               {"releases", toArray(results.releases)},
                               {"recordings", toArray(results.recordings)}});
}

std::optional<CatalogueResults> loadPage(SPBnkStore& cache, const CatalogueUri& uri) {
    const auto stored = cache.get(uri.toString());
    if (!stored) return std::nullopt;
    try {
        CatalogueResults results;
        for (const auto& a : stored->at("artists"))
            results.artists.push_back({a.value("id", ""), a.value("isni", ""), a.value("name", "")});
        for (const auto& r : stored->at("releases"))
            results.releases.push_back({r.value("id", ""), r.value("upc", ""), r.value("title", ""),
                                        r.value("artist", ""), r.value("releaseDate", ""),
                                        r.value("coverArtUri", "")});
        for (const auto& r : stored->at("recordings"))
            results.recordings.push_back({r.value("id", ""), r.value("isrc", ""), r.value("title", ""),
                                          r.value("artist", ""), r.value("durationMs", 0),
                                          r.value("artists", std::vector<std::string>())});
        if (results.size() == 0) return std::nullopt;
        return results;
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

void storeHits(SPBnkStore& cache, const std::string& serviceId, const std::string& query,
               const std::vector<search::SearchResult>& hits) {
    json out = json::array();
    for (const auto& hit : hits)
        out.push_back({{"kind", static_cast<int>(hit.kind)}, {"title", hit.title},
                       {"subtitle", hit.subtitle}, {"uri", hit.uri},
                       {"source", hit.source}, {"entityUri", hit.entityUri}});
    cache.put(hitsKey(serviceId, query), {{"hits", std::move(out)}});
}

std::optional<std::vector<search::SearchResult>> loadHits(SPBnkStore& cache, const std::string& serviceId,
                                                          const std::string& query) {
    const auto stored = cache.get(hitsKey(serviceId, query));
    if (!stored) return std::nullopt;
    try {
        std::vector<search::SearchResult> hits;
        for (const auto& h : stored->at("hits")) {
            const int kind = h.value("kind", -1);
            if (kind < 0 || kind > static_cast<int>(search::EntityKind::Other)) continue;
            hits.push_back({static_cast<search::EntityKind>(kind), h.value("title", ""),
                            h.value("subtitle", ""), h.value("uri", ""), h.value("source", ""),
                            h.value("entityUri", "")});
        }
        if (hits.empty()) return std::nullopt;
        return hits;
    } catch (const json::exception&) {
        return std::nullopt;
    }
}

} // namespace catalogue
} // namespace app
} // namespace space

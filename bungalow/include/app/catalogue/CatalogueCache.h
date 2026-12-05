#pragma once

#include "app/catalogue/CatalogueUri.h"
#include "search/SearchResult.h"

#include "SPBnkStore.h"

#include <optional>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

// How catalogue views and search keep their answers in the view cache.
// Loading gives nullopt when there is nothing worth showing: no entry, an
// empty one, or one that can't be read.

void storePage(SPBnkStore& cache, const CatalogueUri& uri, const CatalogueResults& results);
std::optional<CatalogueResults> loadPage(SPBnkStore& cache, const CatalogueUri& uri);

void storeHits(SPBnkStore& cache, const std::string& serviceId, const std::string& query,
               const std::vector<search::SearchResult>& hits);
std::optional<std::vector<search::SearchResult>> loadHits(SPBnkStore& cache, const std::string& serviceId,
                                                          const std::string& query);

} // namespace catalogue
} // namespace app
} // namespace space

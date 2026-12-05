#pragma once

#include "service/MusicCatalogueService.h"

#include <cstddef>
#include <optional>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

enum class Kind { Artists, Releases, Recordings };

/// "bungalow:catalog:<serviceId>:<kind>[?<params>]": one catalogue page. The
/// parameters carry the search text (q) or the drill-down context (artist,
/// release: catalogue ids).
struct CatalogueUri {
    std::string serviceId;
    Kind        kind = Kind::Artists;
    std::string query;   // q
    std::string artist;  // artist
    std::string release; // release

    std::string toString() const;
    static std::optional<CatalogueUri> parse(const std::string& uri);
};

/// Percent-encodes everything but the RFC 3986 unreserved characters.
std::string urlEncode(const std::string& text);
/// Reverses urlEncode(); also reads "+" as a space.
std::string urlDecode(const std::string& text);

/// What a catalogue page lists; only the vector of the page's kind is filled.
struct CatalogueResults {
    std::vector<service::MusicCatalogueService::Artist>    artists;
    std::vector<service::MusicCatalogueService::Release>   releases;
    std::vector<service::MusicCatalogueService::Recording> recordings;

    std::size_t size() const { return artists.size() + releases.size() + recordings.size(); }
};

/// Asks @p catalogue for the page @p uri names: a drill-down when it has one,
/// otherwise a search for its query, and nothing without either. Blocks, and
/// throws what the catalogue throws.
CatalogueResults fetchPage(service::MusicCatalogueService& catalogue, const CatalogueUri& uri);

} // namespace catalogue
} // namespace app
} // namespace space

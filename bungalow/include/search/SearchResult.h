#pragma once

#include "search/EntityKind.h"

#include <string>

namespace space {
namespace search {

/// One hit returned by a SearchProvider. uri is activated on click: played if
/// the application can play it (e.g. bungalow:track:<id>), otherwise
/// navigated to. source names the contributing provider (Library, …).
struct SearchResult {
    EntityKind kind = EntityKind::Other;
    std::string title;
    std::string subtitle;
    std::string uri;
    std::string source;

    // What the source knows of the result, for telling when sources found the
    // same thing. Any of it may be empty, and then it is read from the title.
    std::string artist;   ///< the credited artists, "A, B"
    std::string release;
    /// A portable reference to the thing itself (musik:isrc:…), which is what
    /// dragging the result into a playlist stores; "" when there is none.
    std::string ref;
    /// The page of the release named by @p release (musik:upc:…), "" when the source doesn't know it.
    std::string releaseUri;
};

} // namespace search
} // namespace space

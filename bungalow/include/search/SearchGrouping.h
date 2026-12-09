#pragma once

#include "search/SearchResult.h"

#include <string>
#include <vector>

namespace space {
namespace search {

/// What a result's title says once the decoration providers put in it is read:
/// "Artist - Song (Radio Edit) [Official Video]" is the song "Song", version
/// "radio edit", by "Artist".
struct ParsedTitle {
    std::string title;    ///< the name without version, features or video decoration
    std::string version;  ///< "remix", "live", "remastered 2011", … lower case; "" for the original
    std::string artist;   ///< from an "Artist - " prefix, when asked for and present
};

/// @p artistPrefix: read an "Artist - Title" title, as video titles are written.
ParsedTitle parseTitle(const std::string& raw, bool artistPrefix = false);

/// Lower case, without punctuation or a leading "the", for comparing names.
std::string normalizeName(const std::string& name);
/// The credited artists of a "A, B & C feat. D" credit, normalised, sorted and
/// joined, so the same artists compare equal in any order.
std::string artistKey(const std::string& credit);

/// Results that are the same thing found by different sources.
struct ResultGroup {
    EntityKind kind = EntityKind::Other;     ///< Recording for songs found more than once
    std::vector<SearchResult> hits;          ///< best first; never empty
    std::string title;                       ///< what the row shows
    std::string subtitle;
    std::string sources;                     ///< the hits' sources, without repeats
    std::string artist;                      ///< the credited artists, from the first hit that names them
    std::string release;                     ///< the release, from the first hit that names one
    std::string releaseUri;                  ///< that release's page, "" when no hit knows it

    /// The hit that plays or opens when the row is activated.
    const SearchResult& primary() const { return hits.front(); }
    /// The portable reference of the first hit that has one, "" for none.
    std::string ref() const;
    bool merged() const { return hits.size() > 1; }
};

/// Groups songs (recordings, tracks and videos) that agree on artists, title
/// and version, and on release when both name one; releases that agree on
/// artist and title; and artists that agree on name. Anything else, such as
/// notices without a uri, stays alone. Groups are ordered by kind, then by
/// the order of their first hit.
std::vector<ResultGroup> groupResults(const std::vector<SearchResult>& results);

} // namespace search
} // namespace space

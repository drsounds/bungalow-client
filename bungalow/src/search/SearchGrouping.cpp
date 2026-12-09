#include "search/SearchGrouping.h"

#include <algorithm>
#include <cctype>
#include <set>

namespace space {
namespace search {
namespace {

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string trim(const std::string& s) {
    const auto first = s.find_first_not_of(" \t");
    if (first == std::string::npos) return "";
    return s.substr(first, s.find_last_not_of(" \t") - first + 1);
}

bool contains(const std::string& text, const char* word) {
    return text.find(word) != std::string::npos;
}

// Decoration of a video title that says nothing about the song.
bool isNoise(const std::string& inner) {
    static const char* const kNoise[] = {"official", "lyric", "audio", "video", "visuali", "hd", "hq", "4k",
                                         "music video", "full album", "explicit", "clip"};
    const std::string text = lower(inner);
    for (const char* word : kNoise)
        if (contains(text, word) && !contains(text, "remix") && !contains(text, "live")) return true;
    return false;
}

// A version of the song: another mix, a live take, a remaster, …
bool isVersion(const std::string& inner) {
    static const char* const kVersions[] = {"remix", "mix", "edit", "version", "remaster", "live", "acoustic",
                                            "instrumental", "demo", "extended", "radio", "club", "dub",
                                            "cover", "karaoke", "reprise", "unplugged", "session"};
    const std::string text = lower(inner);
    for (const char* word : kVersions)
        if (contains(text, word)) return true;
    return false;
}

bool isFeature(const std::string& inner) {
    const std::string text = lower(inner);
    return text.rfind("feat", 0) == 0 || text.rfind("ft.", 0) == 0 || text.rfind("ft ", 0) == 0 ||
           text.rfind("with ", 0) == 0;
}

// Takes a trailing (…) or […] group off @p title; false when there is none.
bool takeGroup(std::string& title, std::string& inner) {
    if (title.empty()) return false;
    const char close = title.back();
    const char open = close == ')' ? '(' : close == ']' ? '[' : 0;
    if (!open) return false;
    const auto start = title.rfind(open);
    if (start == std::string::npos) return false;
    inner = trim(title.substr(start + 1, title.size() - start - 2));
    title = trim(title.substr(0, start));
    return true;
}

} // namespace

std::string normalizeName(const std::string& name) {
    std::string out;
    bool space = true;   // collapses runs and drops a leading space
    for (const char raw : lower(name)) {
        const unsigned char c = static_cast<unsigned char>(raw);
        if (c == '&') {
            out += space ? "and " : " and ";
            space = true;
        } else if (std::isalnum(c) || c >= 0x80) {
            out += raw;
            space = false;
        } else if (!space) {
            out += ' ';
            space = true;
        }
    }
    while (!out.empty() && out.back() == ' ') out.pop_back();
    if (out.rfind("the ", 0) == 0) out.erase(0, 4);
    return out;
}

std::string artistKey(const std::string& credit) {
    // Every separator becomes a comma, then the credit is split there.
    std::string text = " " + lower(credit) + " ";
    for (const char* separator : {" feat. ", " feat ", " featuring ", " ft. ", " ft ", " & ", " and ", " x ",
                                  " with ", ";", "/", " + "}) {
        const std::string sep = separator;
        for (size_t at = text.find(sep); at != std::string::npos; at = text.find(sep, at + 1))
            text.replace(at, sep.size(), ",");
    }
    std::set<std::string> names;
    size_t start = 0;
    while (start <= text.size()) {
        const size_t comma = std::min(text.find(',', start), text.size());
        const std::string name = normalizeName(text.substr(start, comma - start));
        if (!name.empty()) names.insert(name);
        start = comma + 1;
    }
    std::string key;
    for (const auto& name : names) key += (key.empty() ? "" : "|") + name;
    return key;
}

ParsedTitle parseTitle(const std::string& raw, bool artistPrefix) {
    ParsedTitle parsed;
    std::string title = trim(raw);

    // Trailing groups: noise and features go, versions are kept.
    std::string inner;
    std::string version;
    for (std::string rest = title; takeGroup(rest, inner);) {
        if (isNoise(inner) || isFeature(inner)) {
            title = rest;
        } else if (isVersion(inner)) {
            if (version.empty()) version = lower(inner);
            title = rest;
        } else {
            break;
        }
    }

    if (artistPrefix) {
        const auto dash = title.find(" - ");
        if (dash != std::string::npos && dash > 0) {
            parsed.artist = trim(title.substr(0, dash));
            title = trim(title.substr(dash + 3));
        }
    }
    // "Song - Radio Edit", "Song - Remastered 2011".
    const auto dash = title.rfind(" - ");
    if (dash != std::string::npos && dash > 0 && isVersion(title.substr(dash + 3))) {
        if (version.empty()) version = lower(trim(title.substr(dash + 3)));
        title = trim(title.substr(0, dash));
    }

    parsed.title = title.empty() ? trim(raw) : title;
    parsed.version = normalizeName(version);
    return parsed;
}

std::string ResultGroup::ref() const {
    for (const auto& hit : hits)
        if (!hit.ref.empty()) return hit.ref;
    return "";
}

namespace {

enum class Family { Song, Release, Artist, Alone };

Family familyOf(const SearchResult& result) {
    if (result.uri.empty()) return Family::Alone;   // a notice
    switch (result.kind) {
        case EntityKind::Recording:
        case EntityKind::Track:
        case EntityKind::Video:   return Family::Song;
        case EntityKind::Release: return Family::Release;
        case EntityKind::Artist:  return Family::Artist;
        case EntityKind::Other:   break;
    }
    return Family::Alone;
}

// What decides whether two results are the same thing.
struct Identity {
    Family family = Family::Alone;
    std::string title, artist, version, release;
};

Identity identityOf(const SearchResult& result) {
    Identity id;
    id.family = familyOf(result);
    const ParsedTitle parsed = parseTitle(result.title, result.kind == EntityKind::Video && result.artist.empty());
    id.title = normalizeName(parsed.title);
    id.version = parsed.version;
    id.artist = artistKey(result.artist.empty() ? parsed.artist : result.artist);
    id.release = normalizeName(result.release);
    return id;
}

bool same(const Identity& a, const Identity& b) {
    if (a.family == Family::Alone || a.family != b.family) return false;
    if (a.title != b.title) return false;
    switch (a.family) {
        case Family::Artist:  return true;
        case Family::Release: return a.artist == b.artist;
        case Family::Song:
            // Releases only tell songs apart when both sides name one.
            return a.artist == b.artist && a.version == b.version &&
                   (a.release.empty() || b.release.empty() || a.release == b.release);
        case Family::Alone:   break;
    }
    return false;
}

// Which hit of a group plays or opens: what the app can play first.
int rank(const SearchResult& result) {
    switch (result.kind) {
        case EntityKind::Track:     return 0;
        case EntityKind::Video:     return 1;
        case EntityKind::Recording: return 2;
        default:                    return 3;
    }
}

} // namespace

std::vector<ResultGroup> groupResults(const std::vector<SearchResult>& results) {
    std::vector<ResultGroup> groups;
    std::vector<Identity> identities;   // of each group's first hit
    for (const SearchResult& result : results) {
        const Identity id = identityOf(result);
        bool placed = false;
        for (size_t i = 0; i < groups.size() && !placed; ++i) {
            if (!same(identities[i], id)) continue;
            // One hit per source: its better one (a track plays, a recording only opens).
            auto dup = std::find_if(groups[i].hits.begin(), groups[i].hits.end(),
                                    [&](const SearchResult& hit) { return hit.source == result.source; });
            if (dup == groups[i].hits.end())
                groups[i].hits.push_back(result);
            else if (rank(result) < rank(*dup))
                *dup = result;
            // Release known by one hit tells the group's release.
            if (identities[i].release.empty()) identities[i].release = id.release;
            placed = true;
        }
        if (!placed) {
            ResultGroup group;
            group.hits.push_back(result);
            groups.push_back(std::move(group));
            identities.push_back(id);
        }
    }

    for (ResultGroup& group : groups) {
        std::stable_sort(group.hits.begin(), group.hits.end(),
                         [](const SearchResult& a, const SearchResult& b) { return rank(a) < rank(b); });
        const SearchResult& primary = group.hits.front();
        group.kind = primary.kind;
        group.title = primary.title;
        group.subtitle = primary.subtitle;
        if (group.merged() && familyOf(primary) == Family::Song) group.kind = EntityKind::Recording;
        for (const auto& hit : group.hits) {
            if (hit.source.empty() || group.sources.find(hit.source) != std::string::npos) continue;
            group.sources += (group.sources.empty() ? "" : ", ") + hit.source;
        }
        for (const auto& hit : group.hits) {
            if (group.artist.empty() && !hit.artist.empty()) group.artist = hit.artist;
            if (group.release.empty() && !hit.release.empty()) {
                group.release = hit.release;
                group.releaseUri = hit.releaseUri;
            }
            if (group.releaseUri.empty() && group.release == hit.release) group.releaseUri = hit.releaseUri;
        }
        if (group.subtitle.empty() || group.subtitle == primary.source) {
            // A video's subtitle is only its source; the artists make a better detail.
            for (const auto& hit : group.hits)
                if (!hit.artist.empty()) { group.subtitle = hit.artist; break; }
        }
    }
    std::stable_sort(groups.begin(), groups.end(),
                     [](const ResultGroup& a, const ResultGroup& b) { return order(a.kind) < order(b.kind); });
    return groups;
}

} // namespace search
} // namespace space

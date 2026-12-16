#include "app/catalogue/ArtistAssembly.h"

#include "app/library/EntityLinks.h"
#include "search/SearchGrouping.h"

#include <algorithm>
#include <cctype>
#include <exception>

namespace space {
namespace app {
namespace catalogue {
namespace {

std::string rest(const std::string& uri, const char* const prefixes[], size_t count) {
    for (size_t i = 0; i < count; ++i) {
        const std::string prefix = prefixes[i];
        if (uri.rfind(prefix, 0) == 0) return uri.substr(prefix.size());
    }
    return "";
}

std::string cut(std::string text) {
    text = text.substr(0, text.find_first_of("?#"));
    const auto first = text.find_first_not_of(" \t");
    if (first == std::string::npos) return "";
    return text.substr(first, text.find_last_not_of(" \t") - first + 1);
}

bool allDigits(const std::string& text) {
    return !text.empty() && std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c); });
}

// What makes two copies one release: the title and its version.
std::string releaseKey(const SourceRelease& copy) {
    const search::ParsedTitle parsed = search::parseTitle(copy.title);
    return search::normalizeName(parsed.title) + "|" + parsed.version;
}

} // namespace

std::optional<ArtistRef> artistFromUri(const std::string& uri) {
    static const char* const kIsni[] = {"bungalow:isni:", "musik:isni:"};
    static const char* const kMbid[] = {"bungalow:mbid:", "musik:mbid:", "bungalow:musicbrainz:", "musik:musicbrainz:"};
    static const char* const kName[] = {"bungalow:artist:", "musik:artist:"};
    if (const std::string isni = cut(rest(uri, kIsni, 2)); !isni.empty()) return ArtistRef{ArtistRef::Isni, isni};
    if (const std::string mbid = cut(rest(uri, kMbid, 4)); !mbid.empty()) return ArtistRef{ArtistRef::Mbid, mbid};
    const std::string name = cut(rest(uri, kName, 2));
    // "<name>:release:..." is a song ref, "1" the entity resolver's id.
    if (name.empty() || name.find(':') != std::string::npos || allDigits(name)) return std::nullopt;
    return ArtistRef{ArtistRef::Name, links::percentDecode(name)};
}

std::string trackKey(const SourceRelease& copy) {
    return copy.sourceId + "|" + copy.releaseId;
}

std::vector<ReleaseGroup> groupReleases(const std::vector<ArtistSource>& sources) {
    std::vector<ArtistSource> ordered;
    for (const auto& source : sources)
        if (source.library) ordered.push_back(source);
    for (const auto& source : sources)
        if (!source.library) ordered.push_back(source);

    std::vector<ReleaseGroup> groups;
    for (const auto& source : ordered) {
        if (!source.found) continue;
        for (SourceRelease copy : source.releases) {
            copy.sourceId = source.sourceId;
            copy.sourceName = source.sourceName;
            copy.library = source.library;
            copy.found = true;
            const std::string key = releaseKey(copy);
            ReleaseGroup* match = nullptr;
            for (auto& group : groups) {
                const bool sameUpc = !copy.upc.empty() && std::any_of(group.copies.begin(), group.copies.end(),
                    [&](const SourceRelease& other) { return other.upc == copy.upc; });
                if (!sameUpc && group.key != key) continue;
                match = &group;
                break;
            }
            if (!match) {
                groups.emplace_back();
                match = &groups.back();
                match->key = key;
                match->title = copy.title;
            }
            // A source's first copy of a release counts.
            const bool have = std::any_of(match->copies.begin(), match->copies.end(),
                                          [&](const SourceRelease& other) { return other.sourceId == copy.sourceId; });
            if (have) continue;
            if (match->upc.empty()) match->upc = copy.upc;
            if (match->releaseDate.empty()) match->releaseDate = copy.releaseDate;
            match->copies.push_back(std::move(copy));
        }
    }
    // Newest first; ISO dates compare as text, and a missing one sorts last.
    std::stable_sort(groups.begin(), groups.end(), [](const ReleaseGroup& a, const ReleaseGroup& b) {
        if (a.releaseDate.empty() != b.releaseDate.empty()) return !a.releaseDate.empty();
        return a.releaseDate > b.releaseDate;
    });
    return groups;
}

AssembledRelease assembleGroup(const ReleaseGroup& group,
                               const std::function<const std::vector<SourceTrack>*(const std::string&)>& tracks) {
    std::vector<SourceRelease> copies = group.copies;
    for (auto& copy : copies) {
        if (copy.library || !tracks) continue;
        if (const auto* known = tracks(trackKey(copy))) copy.tracks = *known;
    }
    return assembleRelease(group.upc.empty() ? group.key : group.upc, std::move(copies));
}

std::optional<AssembledRelease> completeRelease(const ReleaseGroup& group, const Tracklists& fetched,
                                                const std::set<std::string>& askable, bool allListed, bool shown) {
    ReleaseGroup ready = group;
    ready.copies.clear();
    for (const auto& copy : group.copies) {
        if (copy.library && !allListed && !shown) return std::nullopt;
        SourceRelease filled = copy;
        if (!copy.library) {
            const auto known = fetched.find(trackKey(copy));
            if (known != fetched.end()) {
                // A request that got nothing keeps the tracks known before.
                if (!known->second.empty()) filled.tracks = known->second;
            } else if (filled.tracks.empty() && !copy.releaseId.empty() && askable.count(copy.sourceId) && !shown) {
                return std::nullopt;
            }
        }
        if (!filled.tracks.empty()) ready.copies.push_back(std::move(filled));
    }
    if (ready.copies.empty()) return std::nullopt;
    return assembleGroup(ready, {});
}

ArtistSource fetchArtistSource(service::MusicCatalogueService& catalogue, const ArtistRef& artist,
                               const std::string& knownName, const std::string& knownIsni, int limit) {
    using Catalogue = service::MusicCatalogueService;
    ArtistSource source;
    source.sourceId = catalogue.getId();
    source.sourceName = catalogue.getName();
    try {
        std::string id;
        std::string isni = artist.kind == ArtistRef::Isni ? artist.value : knownIsni;
        std::string name = artist.kind == ArtistRef::Name ? artist.value : knownName;
        if (artist.kind == ArtistRef::Mbid) {
            id = artist.value; // the catalogue's own id, as MusicBrainz's
        } else {
            std::optional<Catalogue::Artist> found;
            if (!isni.empty() && isni.rfind("local:", 0) != 0) found = catalogue.getArtistByIsni(isni);
            if (!found && !name.empty()) {
                // The artist that goes by exactly this name.
                const std::string wanted = search::normalizeName(name);
                for (auto& candidate : catalogue.searchArtists(name))
                    if (search::normalizeName(candidate.name) == wanted) {
                        found = std::move(candidate);
                        break;
                    }
            }
            if (!found) return source;
            id = found->id;
            source.artistName = found->name;
            source.isni = found->isni;
        }
        if (id.empty()) return source;
        source.artistId = id;
        for (auto& release : catalogue.browseReleasesByArtist(id, 0, limit)) {
            SourceRelease copy;
            copy.releaseId = release.id;
            copy.upc = release.upc;
            copy.title = release.title;
            copy.artist = release.artist;
            copy.releaseDate = release.releaseDate;
            copy.coverArt = release.coverArtUri;
            source.releases.push_back(std::move(copy));
        }
        source.found = !source.releases.empty() || artist.kind != ArtistRef::Mbid;
    } catch (const std::exception& failure) {
        source.found = false;
        source.error = failure.what()[0] ? failure.what() : "unavailable";
    }
    return source;
}

} // namespace catalogue
} // namespace app
} // namespace space

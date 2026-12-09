#include "app/catalogue/ReleaseAssembly.h"

#include "search/SearchGrouping.h"

#include <algorithm>
#include <cctype>
#include <exception>

namespace space {
namespace app {
namespace catalogue {
namespace {

// Larger than any release.
constexpr int kTrackLimit = 100;

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string creditOf(const service::MusicCatalogueService::Recording& recording) {
    if (!recording.artist.empty()) return recording.artist;
    std::string joined;
    for (const auto& name : recording.artists) joined += (joined.empty() ? "" : ", ") + name;
    return joined;
}

} // namespace

std::string upcFromUri(const std::string& uri) {
    for (const char* prefix : {"bungalow:upc:", "musik:upc:"}) {
        const std::string head = prefix;
        if (uri.rfind(head, 0) != 0) continue;
        std::string code = uri.substr(head.size());
        // A tab's "#page" or a query isn't part of the code.
        code = code.substr(0, code.find_first_of("?#"));
        const auto first = code.find_first_not_of(" \t");
        if (first == std::string::npos) return "";
        return code.substr(first, code.find_last_not_of(" \t") - first + 1);
    }
    return "";
}

std::string formatTrackNumber(int number) {
    return (number >= 0 && number < 10 ? "0" : "") + std::to_string(number);
}

const TrackVersion* AssembledTrack::on(std::size_t source) const {
    for (const auto& version : versions)
        if (version.source == source) return &version;
    return nullptr;
}

std::string AssembledTrack::title() const { return primary().track.recording.title; }
std::string AssembledTrack::artist() const { return creditOf(primary().track.recording); }

std::string AssembledTrack::isrc() const {
    for (const auto& version : versions)
        if (!version.track.recording.isrc.empty()) return version.track.recording.isrc;
    return "";
}

int AssembledTrack::durationMs() const {
    for (const auto& version : versions)
        if (version.track.recording.durationMs > 0) return version.track.recording.durationMs;
    return 0;
}

bool sameTrack(const SourceTrack& a, const SourceTrack& b) {
    const auto& x = a.recording;
    const auto& y = b.recording;
    if (!x.isrc.empty() && !y.isrc.empty()) return lower(x.isrc) == lower(y.isrc);

    const search::ParsedTitle left = search::parseTitle(x.title);
    const search::ParsedTitle right = search::parseTitle(y.title);
    if (search::normalizeName(left.title).empty() ||
        search::normalizeName(left.title) != search::normalizeName(right.title) || left.version != right.version)
        return false;
    const std::string leftArtists = search::artistKey(creditOf(x));
    const std::string rightArtists = search::artistKey(creditOf(y));
    return leftArtists.empty() || rightArtists.empty() || leftArtists == rightArtists;
}

std::string AssembledRelease::coverArt(std::size_t source) const {
    if (source < sources.size() && !sources[source].coverArt.empty()) return sources[source].coverArt;
    for (const auto& other : sources)
        if (!other.coverArt.empty()) return other.coverArt;
    return "";
}

AssembledRelease assembleRelease(const std::string& upc, std::vector<SourceRelease> sources) {
    AssembledRelease release;
    release.upc = upc;
    for (auto& source : sources) {
        if (!source.error.empty()) release.failures.push_back(source.sourceName + ": " + source.error);
        else if (source.found) release.sources.push_back(std::move(source));
    }
    // The library first, then the catalogues as they were installed.
    std::stable_sort(release.sources.begin(), release.sources.end(),
                     [](const SourceRelease& a, const SourceRelease& b) { return a.library && !b.library; });

    for (const auto& source : release.sources) {
        if (release.title.empty()) release.title = source.title;
        if (release.artist.empty()) release.artist = source.artist;
        if (release.releaseDate.empty()) release.releaseDate = source.releaseDate;
    }

    struct Entry {
        AssembledTrack track;
        int position = 0; // where the first source to list it puts it
    };
    std::vector<Entry> entries;
    for (std::size_t s = 0; s < release.sources.size(); ++s) {
        int index = 0;
        for (SourceTrack track : release.sources[s].tracks) {
            ++index;
            if (track.number <= 0) track.number = index;
            Entry* match = nullptr;
            for (auto& entry : entries) {
                if (entry.track.on(s) || !sameTrack(entry.track.primary().track, track)) continue;
                match = &entry;
                break;
            }
            if (!match) {
                entries.push_back({{}, track.number});
                match = &entries.back();
            }
            match->track.versions.push_back({s, std::move(track)});
        }
    }
    // The first source's order stands; what only later sources have goes by position.
    std::stable_sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        return a.position < b.position;
    });
    int number = 0;
    for (auto& entry : entries) {
        entry.track.number = ++number;
        release.tracks.push_back(std::move(entry.track));
    }
    return release;
}

void fetchTracks(service::MusicCatalogueService& catalogue, SourceRelease& release) {
    release.tracks.clear();
    if (release.releaseId.empty()) return;
    for (auto& recording : catalogue.browseRecordingsByRelease(release.releaseId, 0, kTrackLimit)) {
        SourceTrack track;
        track.recording = std::move(recording);
        release.tracks.push_back(std::move(track));
    }
}

SourceRelease fetchSourceRelease(service::MusicCatalogueService& catalogue, const std::string& upc) {
    SourceRelease source;
    source.sourceId = catalogue.getId();
    source.sourceName = catalogue.getName();
    try {
        const auto release = catalogue.getReleaseByUpc(upc);
        if (!release) return source;
        source.found = true;
        source.releaseId = release->id;
        source.upc = release->upc.empty() ? upc : release->upc;
        source.title = release->title;
        source.artist = release->artist;
        source.releaseDate = release->releaseDate;
        source.coverArt = release->coverArtUri;
        fetchTracks(catalogue, source);
    } catch (const std::exception& failure) {
        source.found = false;
        source.error = failure.what()[0] ? failure.what() : "unavailable";
    }
    return source;
}

} // namespace catalogue
} // namespace app
} // namespace space

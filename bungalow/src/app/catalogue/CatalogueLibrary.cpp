#include "app/catalogue/CatalogueLibrary.h"

#include "Database.h"
#include "app/library/MusicEntityRepository.h"

#include <algorithm>
#include <cctype>
#include <vector>

namespace space {
namespace app {
namespace catalogue {
namespace {

using Recording = service::MusicCatalogueService::Recording;

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::vector<std::string> creditNames(const Recording& recording) {
    if (!recording.artists.empty()) return recording.artists;
    if (!recording.artist.empty()) return {recording.artist};
    return {};
}

// The credits as the library displays them.
std::string joinedCredits(const Recording& recording) {
    std::string joined;
    for (const auto& name : creditNames(recording)) {
        if (!joined.empty()) joined += ", ";
        joined += name;
    }
    return joined;
}

MusicEntityRepository::Tracks matchingTracks(const MusicEntityRepository& library,
                                             const Recording& recording) {
    if (!recording.isrc.empty()) return library.tracksForRecording(recording.isrc);
    MusicEntityRepository::Tracks matches;
    const std::string title = lower(recording.title);
    const std::string artists = lower(joinedCredits(recording));
    for (const auto& track : library.tracks())
        if (lower(track->name()) == title && lower(track->artistNames()) == artists)
            matches.push_back(track);
    return matches;
}

std::vector<Database::ArtistRelationship> credits(Database& db, const Recording& recording) {
    std::vector<Database::ArtistRelationship> result;
    auto known = db.getAllArtists();
    for (const auto& name : creditNames(recording)) {
        const std::string wanted = lower(name);
        if (std::any_of(result.begin(), result.end(),
                        [&](const Database::ArtistRelationship& c) { return lower(c.artistName) == wanted; }))
            continue;
        const auto existing = std::find_if(known.begin(), known.end(),
            [&](const Database::ArtistRecord& a) { return lower(a.name) == wanted; });
        Database::ArtistRelationship credit;
        if (existing != known.end()) {
            credit.artistIsni = existing->isni;
            credit.artistName = existing->name;
        } else {
            credit.artistIsni = Database::generateLocalId();
            credit.artistName = name;
            db.upsertArtist(credit.artistIsni, credit.artistName);
            known.push_back({credit.artistIsni, credit.artistName});
        }
        credit.number = static_cast<int>(result.size());
        credit.isPrimary = result.empty();
        result.push_back(credit);
    }
    return result;
}

} // namespace

LibraryState libraryState(const MusicEntityRepository& library, const Recording& recording) {
    LibraryState state;
    for (const auto& track : matchingTracks(library, recording)) {
        state.saved = state.saved || track->saved();
        // A track with a local file is the one to play.
        if (!state.trackId || (state.playUri.empty() && !track->playUri().empty())) {
            state.trackId = track->trackId();
            state.playUri = track->playUri();
        }
    }
    return state;
}

std::int64_t saveToLibrary(Database& db, const Recording& recording) {
    std::int64_t trackId = 0;
    {
        const MusicEntityRepository library(db);
        trackId = libraryState(library, recording).trackId;
    }
    if (!trackId) {
        const std::string isrc = recording.isrc.empty() ? Database::generateLocalId() : recording.isrc;
        if (db.getRecording(isrc).isrc.empty()) {
            db.upsertRecording(isrc, recording.title, "");
            db.setRecordingArtists(isrc, credits(db, recording));
        }
        trackId = db.upsertTrack(isrc, "");
    }
    if (trackId <= 0) return 0;
    db.ensureSave(trackId);
    return trackId;
}

void removeFromLibrary(Database& db, const Recording& recording) {
    const MusicEntityRepository library(db);
    for (const auto& track : matchingTracks(library, recording))
        if (track->saved()) db.removeSave(track->trackId());
}

} // namespace catalogue
} // namespace app
} // namespace space

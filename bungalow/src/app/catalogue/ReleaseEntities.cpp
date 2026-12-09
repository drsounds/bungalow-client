#include "app/catalogue/ReleaseEntities.h"

#include "app/catalogue/CatalogueEntities.h"
#include "service/AvailabilityResolver.h"

namespace space {
namespace app {
namespace catalogue {
namespace {

const char* const kSeparator = "  ";

std::string line(int number, const std::string& title) {
    return formatTrackNumber(number) + kSeparator + title;
}

} // namespace

// ── Entities ─────────────────────────────────────────────────────────────────

std::string AssembledReleaseEntity::text(MusicColumn column) const {
    switch (column) {
    case MusicColumn::Date: return m_release->releaseDate;
    case MusicColumn::Upc:  return m_release->upc;
    case MusicColumn::Duration: {
        int total = 0;
        for (const auto& track : m_release->tracks) total += track.durationMs();
        return formatDuration(total);
    }
    default: return MusicEntity::text(column);
    }
}

const TrackVersion* AssembledTrackEntity::libraryVersion() const {
    for (const auto& version : track().versions)
        if (m_release->sources[version.source].library) return &version;
    return nullptr;
}

const TrackVersion* AssembledTrackEntity::catalogueVersion() const {
    for (const auto& version : track().versions)
        if (!m_release->sources[version.source].library) return &version;
    return nullptr;
}

bool AssembledTrackEntity::saved() const {
    const TrackVersion* library = libraryVersion();
    return library && library->track.saved;
}

std::string AssembledTrackEntity::playUri() const {
    const TrackVersion* library = libraryVersion();
    return library ? library->track.playUri : "";
}

int64_t AssembledTrackEntity::trackId() const {
    const TrackVersion* library = libraryVersion();
    return library ? library->track.trackId : 0;
}

std::string AssembledTrackEntity::text(MusicColumn column) const {
    switch (column) {
    case MusicColumn::Number:   return formatTrackNumber(track().number);
    case MusicColumn::Isrc:     return track().isrc();
    case MusicColumn::Saved:    return saved() ? "Yes" : "";
    case MusicColumn::Duration: return formatDuration(track().durationMs());
    case MusicColumn::Date:     return "";
    default:                    return MusicEntity::text(column);
    }
}

// ── ReleaseDataSource ────────────────────────────────────────────────────────

ReleaseDataSource::ReleaseDataSource()
    : MusicEntityDataSource({MusicColumn::Number, MusicColumn::Name, MusicColumn::Artists, MusicColumn::Isrc,
                             MusicColumn::Saved, MusicColumn::Duration}) {}

void ReleaseDataSource::setRelease(const std::shared_ptr<const AssembledRelease>& release) {
    if (!release || release->empty()) {
        setEntities(std::vector<std::shared_ptr<const MusicEntity>>());
        return;
    }
    std::vector<std::shared_ptr<const MusicEntity>> rows;
    rows.push_back(std::make_shared<AssembledReleaseEntity>(release));
    for (std::size_t i = 0; i < release->tracks.size(); ++i)
        rows.push_back(std::make_shared<AssembledTrackEntity>(release, i));
    setEntities(rows);
}

bool ReleaseDataSource::isRowExpandable(int row) {
    // A track may be playable on a service that isn't a catalogue, which is found when it is opened.
    return rowAs<AssembledTrackEntity>(row) || rowAs<AssembledReleaseEntity>(row);
}

std::vector<SPTableDataSource::Detail> ReleaseDataSource::getRowDetails(int row) {
    std::vector<Detail> details;
    if (const auto release = rowAs<AssembledReleaseEntity>(row)) {
        const AssembledRelease& assembled = release->release();
        for (std::size_t s = 0; s < assembled.sources.size(); ++s) {
            const SourceRelease& source = assembled.sources[s];
            std::string heading = source.title.empty() ? assembled.title : source.title;
            if (!source.artist.empty()) heading += "  (" + source.artist + ")";
            details.push_back({heading, source.library ? "icons/MusicFile.svg" : "", "", "", source.sourceName, false});
            for (const auto& track : assembled.tracks) {
                const TrackVersion* version = track.on(s);
                const std::string title = version ? version->track.recording.title : track.title();
                details.push_back({line(track.number, title), "", "", "", version ? "" : "not on " + source.sourceName,
                                   !version});
            }
        }
        for (const auto& failure : assembled.failures) details.push_back({failure, "", "", "", "", true});
        return details;
    }

    const auto track = rowAs<AssembledTrackEntity>(row);
    if (!track) return details;
    const AssembledRelease& assembled = track->release();
    std::vector<std::string> shown; // sources whose copy is listed, so a service isn't listed twice
    for (const auto& version : track->track().versions) {
        const SourceRelease& source = assembled.sources[version.source];
        const std::string title = version.track.recording.title;
        if (source.library) {
            details.push_back({line(version.track.number, title), "icons/MusicFile.svg", version.track.playUri, "",
                               source.sourceName, false});
        } else {
            details.push_back({line(version.track.number, title), "", "", "", source.sourceName, false});
        }
        shown.push_back(source.sourceId);
    }

    // The services that can play it: found by ISRC or else by title and artist.
    const auto resolver = availabilityResolver();
    service::PlayRequest request;
    if (resolver && requestFor(*track, request)) {
        const service::TrackAvailability availability = resolver->availabilityFor(request);
        if (!availability.resolved) {
            details.push_back({"Looking for this track on your services\xE2\x80\xA6", "", "", "", "", false});
        } else {
            for (const auto& version : availability.versions) {
                if (version.local) continue; // the library's copy is listed above
                bool listed = false;
                for (const auto& id : shown) listed = listed || id == version.serviceId;
                if (listed) continue;
                const std::string title = version.title.empty() ? track->name() : version.title;
                details.push_back({line(track->track().number, title),
                                   version.iconPath.empty() ? "icons/MusicNote.svg" : version.iconPath, version.uri,
                                   version.serviceId, version.serviceName, false});
            }
        }
    }
    return details;
}

std::vector<std::string> ReleaseDataSource::getRowBadges(int row) {
    // The release row has no badge of its own; a track shows the services that can play it.
    return rowAs<AssembledTrackEntity>(row) ? MusicEntityDataSource::getRowBadges(row) : std::vector<std::string>();
}

} // namespace catalogue
} // namespace app
} // namespace space

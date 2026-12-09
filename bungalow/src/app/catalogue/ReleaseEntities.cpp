#include "app/catalogue/ReleaseEntities.h"

#include "app/catalogue/CatalogueEntities.h"
#include "service/AvailabilityResolver.h"

#include <algorithm>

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

// ── VersionTrackEntity ───────────────────────────────────────────────────────

std::string VersionTrackEntity::name() const {
    const AssembledTrack& track = m_release->tracks[m_track];
    const TrackVersion* version = track.on(m_source);
    return version ? version->track.recording.title : track.title();
}

std::string VersionTrackEntity::artistNames() const {
    const AssembledTrack& track = m_release->tracks[m_track];
    const TrackVersion* version = track.on(m_source);
    const auto& recording = version ? version->track.recording : track.primary().track.recording;
    return recording.artist;
}

std::string VersionTrackEntity::text(MusicColumn column) const {
    const AssembledTrack& track = m_release->tracks[m_track];
    const TrackVersion* version = track.on(m_source);
    switch (column) {
    case MusicColumn::Number:   return formatTrackNumber(version ? version->track.number : track.number);
    case MusicColumn::Duration: return version ? formatDuration(version->track.recording.durationMs) : "";
    default:                    return MusicEntity::text(column);
    }
}

// ── ReleaseDataSource ────────────────────────────────────────────────────────

ReleaseDataSource::ReleaseDataSource()
    : MusicEntityDataSource({MusicColumn::Number, MusicColumn::Name, MusicColumn::Artists, MusicColumn::Saved,
                             MusicColumn::Duration}) {}

int ReleaseDataSource::getColumnWeight(int column) {
    // The number is narrow, the title the widest.
    static const int kWeights[] = {1, 6, 4, 1, 1};
    return column >= 0 && column < 5 ? kWeights[column] : 1;
}

int ReleaseDataSource::spacerAfter(std::size_t tracks) {
    const int block = kHeadingHeight + static_cast<int>(tracks) * kRowHeight;
    const int cover = kInset - 16;
    return std::max(kBlockGap, cover + kBlockGap - block);
}

void ReleaseDataSource::setRelease(const std::shared_ptr<const AssembledRelease>& release) {
    m_release = release;
    rebuild();
}

void ReleaseDataSource::rebuild() {
    std::vector<std::shared_ptr<const MusicEntity>> rows;
    if (m_release && !m_release->empty()) {
        const auto& release = m_release;
        rows.push_back(std::make_shared<AssembledReleaseEntity>(release));
        for (std::size_t i = 0; i < release->tracks.size(); ++i)
            rows.push_back(std::make_shared<AssembledTrackEntity>(release, i));
        rows.push_back(std::make_shared<SpacerEntity>(spacerAfter(release->tracks.size())));
        if (m_versionsShown) {
            for (std::size_t source = 1; source < release->sources.size(); ++source) {
                rows.push_back(std::make_shared<VersionHeadingEntity>(release, source));
                for (std::size_t i = 0; i < release->tracks.size(); ++i)
                    rows.push_back(std::make_shared<VersionTrackEntity>(release, i, source));
                rows.push_back(std::make_shared<SpacerEntity>(spacerAfter(release->tracks.size())));
            }
        }
    }
    setEntities(rows);
}

void ReleaseDataSource::rowExpanded(int row) {
    if (rowAs<AssembledReleaseEntity>(row)) {
        m_versionsShown = true;
        rebuild();
    } else {
        MusicEntityDataSource::rowExpanded(row); // a track: starts asking the services
    }
}

void ReleaseDataSource::rowCollapsed(int row) {
    if (row == 0 && m_versionsShown) {
        m_versionsShown = false;
        rebuild();
    }
}

bool ReleaseDataSource::isRowExpandable(int row) {
    if (rowAs<AssembledReleaseEntity>(row)) return m_release && m_release->sources.size() > 1;
    // A track may be playable on a service that isn't a catalogue, which is found when it is opened.
    return rowAs<AssembledTrackEntity>(row) != nullptr;
}

SPTableDataSource::RowLook ReleaseDataSource::getRowLook(int row) {
    RowLook look;
    look.kind = RowLook::Line;
    if (const auto release = rowAs<AssembledReleaseEntity>(row)) {
        look.kind = RowLook::Heading;
        look.height = kHeadingHeight;
        look.title = release->name();
        look.image = m_release->coverArt(0);
    } else if (const auto version = rowAs<VersionHeadingEntity>(row)) {
        look.kind = RowLook::Heading;
        look.height = kHeadingHeight;
        look.title = version->name();
        look.label = version->source().sourceName;
        look.image = version->cover();
    } else if (const auto spacer = rowAs<SpacerEntity>(row)) {
        look.kind = RowLook::Spacer;
        look.height = spacer->height();
    } else if (const auto track = rowAs<AssembledTrackEntity>(row)) {
        // Every other line of a block is striped, from its first.
        look.striped = track->track().number % 2 == 1;
        look.dimFirst = true;
        look.wrapBand = true;
    } else if (const auto copy = rowAs<VersionTrackEntity>(row)) {
        look.missing = copy->missing();
        look.dimFirst = true;
        // Lines alternate from the block's first; the heading is the row before it.
        int index = 0;
        for (int back = row - 1; back >= 0 && rowAs<VersionTrackEntity>(back); --back) ++index;
        look.striped = index % 2 == 0;
    }
    return look;
}

std::vector<SPTableDataSource::Detail> ReleaseDataSource::getRowDetails(int row) {
    std::vector<Detail> details;
    // The heading's arrow opens the blocks, not an area of its own.
    const auto track = rowAs<AssembledTrackEntity>(row);
    if (!track) return details;
    const AssembledRelease& assembled = track->release();
    std::vector<std::string> shown; // sources whose copy is listed, so a service isn't listed twice
    bool first = true;
    for (const auto& version : track->track().versions) {
        const SourceRelease& source = assembled.sources[version.source];
        shown.push_back(source.sourceId);
        // The row itself is the first copy.
        if (first) {
            first = false;
            continue;
        }
        details.push_back({line(version.track.number, version.track.recording.title),
                           source.library ? "icons/MusicFile.svg" : "", source.library ? version.track.playUri : "", "",
                           source.sourceName, false});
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
                if (version.local && track->libraryVersion()) {
                    // The library's copy is the row or listed above.
                    continue;
                }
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
    // Only a track shows the services that can play it.
    return rowAs<AssembledTrackEntity>(row) ? MusicEntityDataSource::getRowBadges(row) : std::vector<std::string>();
}

} // namespace catalogue
} // namespace app
} // namespace space

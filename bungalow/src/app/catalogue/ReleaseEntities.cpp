#include "app/catalogue/ReleaseEntities.h"

#include "app/catalogue/CatalogueUri.h"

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

namespace {

// The page of a source's copy of a release: by its UPC, else the catalogue's list of its
// recordings. "" when it has neither.
std::string pageOf(const SourceRelease& copy) {
    if (!copy.upc.empty()) return links::releaseUri(copy.upc);
    if (copy.library || copy.releaseId.empty()) return "";
    return CatalogueUri{copy.sourceId, Kind::Recordings, {}, {}, copy.releaseId}.toString();
}

// What a release is told apart by across rebuilds: its UPC, or else its first title.
std::string releaseKeyOf(const AssembledRelease& release, std::size_t position) {
    return release.upc.empty() ? "#" + std::to_string(position) + release.title : release.upc;
}

} // namespace

void ReleaseDataSource::setReleases(std::vector<std::shared_ptr<const AssembledRelease>> releases) {
    m_releases = std::move(releases);
    // Only releases still there stay open.
    std::set<std::string> present;
    for (std::size_t i = 0; i < m_releases.size(); ++i) present.insert(releaseKeyOf(*m_releases[i], i));
    for (auto it = m_open.begin(); it != m_open.end();) it = present.count(*it) ? std::next(it) : m_open.erase(it);
    rebuild();
}

std::shared_ptr<const AssembledRelease> ReleaseDataSource::releaseOf(int row) const {
    if (row < 0 || row >= static_cast<int>(m_rowRelease.size())) return nullptr;
    return m_releases[m_rowRelease[row]];
}

void ReleaseDataSource::rebuild() {
    std::vector<std::shared_ptr<const MusicEntity>> rows;
    m_keys.clear();
    m_rowRelease.clear();
    const auto add = [&](std::shared_ptr<const MusicEntity> row, std::string key, std::size_t release) {
        rows.push_back(std::move(row));
        m_keys.push_back(std::move(key));
        m_rowRelease.push_back(release);
    };
    for (std::size_t r = 0; r < m_releases.size(); ++r) {
        const auto& release = m_releases[r];
        if (!release || release->empty()) continue;
        const std::string key = releaseKeyOf(*release, r);
        add(std::make_shared<AssembledReleaseEntity>(release), "h:" + key, r);
        for (std::size_t i = 0; i < release->tracks.size(); ++i)
            add(std::make_shared<AssembledTrackEntity>(release, i), "t:" + key + ":" + std::to_string(i), r);
        add(std::make_shared<SpacerEntity>(spacerAfter(release->tracks.size()), true), "s:" + key, r);
        if (!m_open.count(key)) continue;
        for (std::size_t source = 1; source < release->sources.size(); ++source) {
            const std::string at = key + ":" + std::to_string(source);
            add(std::make_shared<VersionHeadingEntity>(release, source), "vh:" + at, r);
            for (std::size_t i = 0; i < release->tracks.size(); ++i)
                add(std::make_shared<VersionTrackEntity>(release, i, source), "vt:" + at + ":" + std::to_string(i), r);
            add(std::make_shared<SpacerEntity>(spacerAfter(release->tracks.size()), false), "vs:" + at, r);
        }
    }
    setEntities(rows);
}

bool ReleaseDataSource::takeRowRemap(std::map<int, int>& remap) {
    if (m_keysAtLastRemap == m_keys) return false;
    std::map<std::string, int> now;
    for (std::size_t i = 0; i < m_keys.size(); ++i) now[m_keys[i]] = static_cast<int>(i);
    for (std::size_t i = 0; i < m_keysAtLastRemap.size(); ++i) {
        const auto found = now.find(m_keysAtLastRemap[i]);
        if (found != now.end()) remap[static_cast<int>(i)] = found->second;
    }
    m_keysAtLastRemap = m_keys;
    return true;
}

void ReleaseDataSource::rowExpanded(int row) {
    if (rowAs<AssembledReleaseEntity>(row)) {
        const auto release = releaseOf(row);
        if (release && release->sources.size() > 1) {
            std::size_t index = m_rowRelease[row];
            m_open.insert(releaseKeyOf(*release, index));
            rebuild();
        }
    } else {
        MusicEntityDataSource::rowExpanded(row); // a track: starts asking the services
    }
}

void ReleaseDataSource::rowCollapsed(int row) {
    if (!rowAs<AssembledReleaseEntity>(row)) return;
    const auto release = releaseOf(row);
    if (release && m_open.erase(releaseKeyOf(*release, m_rowRelease[row]))) rebuild();
}

bool ReleaseDataSource::isRowExpandable(int row) {
    if (rowAs<AssembledReleaseEntity>(row)) {
        const auto release = releaseOf(row);
        return release && release->sources.size() > 1;
    }
    // A track may be playable on a service that isn't a catalogue, which is found when it is opened.
    return rowAs<AssembledTrackEntity>(row) != nullptr;
}

SPTableDataSource::RowLook ReleaseDataSource::getRowLook(int row) {
    RowLook look;
    look.kind = RowLook::Line;
    if (const auto release = rowAs<AssembledReleaseEntity>(row)) {
        look.kind = RowLook::Heading;
        look.height = kHeadingHeight;
        if (m_showTitles) look.title = release->name();
        look.image = release->release().coverArt(0);
        // The assembled upc may be a stand-in made of the title, so ask the sources' copies.
        if (m_showTitles) {
            const auto& sources = release->release().sources;
            for (const auto& copy : sources)
                if (!copy.upc.empty()) { look.titleUri = pageOf(copy); break; }
            for (std::size_t i = 0; i < sources.size() && look.titleUri.empty(); ++i)
                look.titleUri = pageOf(sources[i]);
        }
    } else if (const auto version = rowAs<VersionHeadingEntity>(row)) {
        look.kind = RowLook::Heading;
        look.height = kHeadingHeight;
        if (m_showTitles) look.title = version->name();
        look.label = version->source().sourceName;
        look.image = version->cover();
        if (m_showTitles) look.titleUri = pageOf(version->source());
    } else if (const auto spacer = rowAs<SpacerEntity>(row)) {
        look.kind = RowLook::Spacer;
        look.height = spacer->height();
        look.rule = spacer->rule();
    } else if (const auto track = rowAs<AssembledTrackEntity>(row)) {
        // Lines alternate shade, counted from the block's first line
        // (not the track number, which needn't start at 1 or run without gaps).
        int index = 0;
        for (int back = row - 1; back >= 0 && rowAs<AssembledTrackEntity>(back); --back) ++index;
        look.stripeIndex = index + 1; // the skin shades odd positions, so the first line (and every other) is shaded
        look.dimFirst = true;
        look.wrapBand = true;
    } else if (const auto copy = rowAs<VersionTrackEntity>(row)) {
        look.missing = copy->missing();
        look.dimFirst = true;
        // Lines alternate from the block's first; the heading is the row before it.
        int index = 0;
        for (int back = row - 1; back >= 0 && rowAs<VersionTrackEntity>(back); --back) ++index;
        look.stripeIndex = index + 1; // the skin shades odd positions, so the first line (and every other) is shaded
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
                           source.library && version.track.playUri.rfind("file://", 0) == 0 ? "icons/MusicFile.svg" : "", source.library ? version.track.playUri : "", "",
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
                                   version.iconPath, version.uri,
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

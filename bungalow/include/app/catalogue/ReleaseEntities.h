#pragma once

#include "app/catalogue/ReleaseAssembly.h"
#include "app/library/MusicEntityDataSource.h"

#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// The first row of the release view: the release itself, which opens to the
/// copies each source has of it.
class AssembledReleaseEntity final : public MusicEntity {
public:
    explicit AssembledReleaseEntity(std::shared_ptr<const AssembledRelease> release)
        : m_release(std::move(release)) {}

    const AssembledRelease& release() const { return *m_release; }

    std::string id() const override { return m_release->upc; }
    std::string name() const override { return m_release->title.empty() ? m_release->upc : m_release->title; }
    std::string uri() const override { return "musik:upc:" + m_release->upc; }
    bool        isPlayable() const override { return true; } // not greyed out: it plays its tracks
    std::string artistNames() const override { return m_release->artist; }
    std::string text(MusicColumn column) const override;

private:
    std::shared_ptr<const AssembledRelease> m_release;
};

/// A song of the release as a track row, whichever sources have it. It plays
/// the library's file when there is one, and is otherwise resolved across the
/// music services by ISRC, or by title and artist.
class AssembledTrackEntity final : public MusicEntity {
public:
    AssembledTrackEntity(std::shared_ptr<const AssembledRelease> release, std::size_t index)
        : m_release(std::move(release)), m_index(index) {}

    const AssembledRelease& release() const { return *m_release; }
    const AssembledTrack&   track() const { return m_release->tracks[m_index]; }
    /// The library's copy, nullptr when it has none.
    const TrackVersion*     libraryVersion() const;
    /// The first catalogue's copy, nullptr when only the library has it.
    const TrackVersion*     catalogueVersion() const;
    bool saved() const;

    std::string id() const override { return std::to_string(track().number); }
    std::string name() const override { return track().title(); }
    std::string uri() const override { return track().isrc().empty() ? "" : "musik:isrc:" + track().isrc(); }
    std::string playUri() const override;
    std::string artistNames() const override { return track().artist(); }
    int64_t     trackId() const override;
    std::string isrc() const override { return track().isrc(); }
    bool        isResolvable() const override { return !track().title().empty(); }
    std::string text(MusicColumn column) const override;

private:
    std::shared_ptr<const AssembledRelease> m_release;
    std::size_t m_index;
};

/// The rows of the release view: the release, then its tracks. A track opens
/// to the copies the sources have of it and the services that can play it; the
/// release opens to each source's copy of the release, listing the tracks it
/// lacks in red.
class ReleaseDataSource final : public MusicEntityDataSource {
public:
    ReleaseDataSource();

    /// Replaces the rows with the release's, or with none when it is empty.
    void setRelease(const std::shared_ptr<const AssembledRelease>& release);

    bool isRowExpandable(int row) override;
    std::vector<Detail> getRowDetails(int row) override;
    std::vector<std::string> getRowBadges(int row) override;
};

} // namespace catalogue
} // namespace app
} // namespace space

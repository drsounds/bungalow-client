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

/// The heading of another source's copy of the release, shown when the release is open.
class VersionHeadingEntity final : public MusicEntity {
public:
    VersionHeadingEntity(std::shared_ptr<const AssembledRelease> release, std::size_t source)
        : m_release(std::move(release)), m_source(source) {}

    const SourceRelease& source() const { return m_release->sources[m_source]; }
    std::string cover() const { return m_release->coverArt(m_source); }

    std::string id() const override { return "version:" + source().sourceId; }
    std::string name() const override { return source().title.empty() ? m_release->title : source().title; }
    std::string uri() const override { return ""; }
    bool        isPlayable() const override { return true; } // informational: not greyed out

private:
    std::shared_ptr<const AssembledRelease> m_release;
    std::size_t m_source;
};

/// A track of another source's copy of the release. When that source lacks the
/// track the row says so, in red, with the title the other sources give it.
class VersionTrackEntity final : public MusicEntity {
public:
    VersionTrackEntity(std::shared_ptr<const AssembledRelease> release, std::size_t track, std::size_t source)
        : m_release(std::move(release)), m_track(track), m_source(source) {}

    bool missing() const { return m_release->tracks[m_track].on(m_source) == nullptr; }

    std::string id() const override { return "version:" + m_release->sources[m_source].sourceId + ":" + std::to_string(m_track); }
    std::string name() const override;
    std::string uri() const override { return ""; }
    bool        isPlayable() const override { return true; } // informational: not greyed out
    std::string artistNames() const override;
    std::string text(MusicColumn column) const override;

private:
    std::shared_ptr<const AssembledRelease> m_release;
    std::size_t m_track;
    std::size_t m_source;
};

/// Empty space after a block, so its picture ends before the next block starts.
class SpacerEntity final : public MusicEntity {
public:
    explicit SpacerEntity(int height) : m_height(height) {}
    int height() const { return m_height; }

    std::string id() const override { return "spacer"; }
    std::string name() const override { return ""; }
    std::string uri() const override { return ""; }
    bool        isPlayable() const override { return true; }

private:
    int m_height;
};

/// The rows of the release view, drawn after the mockups: the release as a
/// heading with its cover, then its tracks as lines, a track opening to the
/// copies the sources have of it and the services that can play it. The
/// heading opens to the other sources' copies of the release: each a block of
/// its own, with its source named, listing the tracks it lacks in red.
class ReleaseDataSource final : public MusicEntityDataSource {
public:
    ReleaseDataSource();

    /// Replaces the rows with the release's, or with none when it is empty.
    void setRelease(const std::shared_ptr<const AssembledRelease>& release);

    // The heading's arrow shows or hides the other copies of the release.
    void rowExpanded(int row) override;
    void rowCollapsed(int row) override;
    bool isRowExpandable(int row) override;
    std::vector<Detail> getRowDetails(int row) override;
    std::vector<std::string> getRowBadges(int row) override;

    RowLook getRowLook(int row) override;
    bool showsColumnHeader() override { return false; }
    int  getImageInset() override { return kInset; }
    bool drawsCard() override { return m_versionsShown; }
    int  getColumnWeight(int column) override;

    static constexpr int kInset = 136;           ///< room for a cover and its margins
    static constexpr int kHeadingHeight = 36;
    static constexpr int kRowHeight = 18;
    static constexpr int kBlockGap = 12;         ///< space between blocks, at least

private:
    void rebuild();
    /// The space after a block of @p tracks lines: enough to hold its cover.
    static int spacerAfter(std::size_t tracks);

    std::shared_ptr<const AssembledRelease> m_release;
    bool m_versionsShown = false;
};

} // namespace catalogue
} // namespace app
} // namespace space

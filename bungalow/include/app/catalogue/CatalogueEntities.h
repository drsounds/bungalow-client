#pragma once

#include "app/catalogue/CatalogueLibrary.h"
#include "app/catalogue/EntityRegistry.h"
#include "app/library/MusicEntity.h"

#include <string>

namespace space {
namespace app {
namespace catalogue {

/// A catalogue artist as a table row.
class CatalogueArtistEntity final : public MusicEntity {
public:
    explicit CatalogueArtistEntity(service::MusicCatalogueService::Artist artist)
        : m_artist(std::move(artist)) {}

    const service::MusicCatalogueService::Artist& artist() const { return m_artist; }

    std::string id() const override { return m_artist.id; }
    std::string name() const override { return m_artist.name; }
    std::string uri() const override { return artistUri(m_artist.isni); }
    bool        isPlayable() const override { return true; } // not greyed out: rows open their releases
    std::string text(MusicColumn column) const override;

private:
    service::MusicCatalogueService::Artist m_artist;
};

/// A catalogue release as a table row.
class CatalogueReleaseEntity final : public MusicEntity {
public:
    explicit CatalogueReleaseEntity(service::MusicCatalogueService::Release release)
        : m_release(std::move(release)) {}

    const service::MusicCatalogueService::Release& release() const { return m_release; }

    std::string id() const override { return m_release.id; }
    std::string name() const override { return m_release.title; }
    std::string uri() const override { return releaseUri(m_release.upc); }
    std::string artistNames() const override { return m_release.artist; }
    bool        isPlayable() const override { return true; } // not greyed out: rows open their recordings
    std::string text(MusicColumn column) const override;

private:
    service::MusicCatalogueService::Release m_release;
};

/// A catalogue recording as a table row. It plays the library's file when
/// there is one, and is otherwise resolved by ISRC across the music services.
class CatalogueRecordingEntity final : public MusicEntity {
public:
    CatalogueRecordingEntity(service::MusicCatalogueService::Recording recording, LibraryState library)
        : m_recording(std::move(recording)), m_library(std::move(library)) {}

    const service::MusicCatalogueService::Recording& recording() const { return m_recording; }
    bool saved() const { return m_library.saved; }

    std::string id() const override { return m_recording.id; }
    std::string name() const override { return m_recording.title; }
    std::string uri() const override { return recordingUri(m_recording.isrc); }
    std::string artistNames() const override { return m_recording.artist; }
    std::string playUri() const override { return m_library.playUri; }
    int64_t     trackId() const override { return m_library.trackId; }
    std::string isrc() const override { return m_recording.isrc; }
    std::string text(MusicColumn column) const override;

private:
    service::MusicCatalogueService::Recording m_recording;
    LibraryState m_library;
};

/// An entity known from the registry: a stored musik: URI the library has
/// nothing for, shown with what a catalogue once told about it. A recording is
/// resolved by ISRC across the music services.
class RegisteredEntity final : public MusicEntity {
public:
    /// @p uri is the reference as stored, which may spell it differently.
    RegisteredEntity(std::string uri, EntityRecord record)
        : m_uri(std::move(uri)), m_record(std::move(record)) {}

    const EntityRecord& record() const { return m_record; }
    /// The catalogue page that lists an artist's releases or a release's
    /// recordings; "" for anything else.
    std::string pageUri() const;

    std::string id() const override { return m_uri; }
    std::string uri() const override { return m_uri; }
    std::string name() const override { return m_record.name; }
    std::string artistNames() const override { return m_record.artists; }
    std::string isrc() const override;
    std::string text(MusicColumn column) const override;

private:
    std::string  m_uri;
    EntityRecord m_record;
};

/// "m:ss" ("h:mm:ss" from an hour), or "" for an unknown (zero) duration.
std::string formatDuration(int milliseconds);

} // namespace catalogue
} // namespace app
} // namespace space

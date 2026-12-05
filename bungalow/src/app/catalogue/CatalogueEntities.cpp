#include "app/catalogue/CatalogueEntities.h"

#include "app/catalogue/CatalogueUri.h"

namespace space {
namespace app {
namespace catalogue {

std::string formatDuration(int milliseconds) {
    if (milliseconds <= 0) return "";
    const int total = (milliseconds + 500) / 1000;
    const auto twoDigits = [](int value) { return (value < 10 ? "0" : "") + std::to_string(value); };
    if (total >= 3600)
        return std::to_string(total / 3600) + ":" + twoDigits(total / 60 % 60) + ":" + twoDigits(total % 60);
    return std::to_string(total / 60) + ":" + twoDigits(total % 60);
}

std::string RegisteredEntity::pageUri() const {
    if (m_record.serviceId.empty() || m_record.catalogueId.empty()) return "";
    if (m_record.kind == search::EntityKind::Artist)
        return CatalogueUri{m_record.serviceId, Kind::Releases, {}, m_record.catalogueId, {}}.toString();
    if (m_record.kind == search::EntityKind::Release)
        return CatalogueUri{m_record.serviceId, Kind::Recordings, {}, {}, m_record.catalogueId}.toString();
    return "";
}

std::string RegisteredEntity::isrc() const {
    return m_record.kind == search::EntityKind::Recording ? m_record.identifier : "";
}

std::string RegisteredEntity::text(MusicColumn column) const {
    const auto identifier = [this](search::EntityKind kind) {
        return m_record.kind == kind ? m_record.identifier : std::string();
    };
    switch (column) {
    case MusicColumn::Date:     return m_record.releaseDate;
    case MusicColumn::Duration: return formatDuration(m_record.durationMs);
    case MusicColumn::Isni:     return identifier(search::EntityKind::Artist);
    case MusicColumn::Upc:      return identifier(search::EntityKind::Release);
    case MusicColumn::Isrc:     return identifier(search::EntityKind::Recording);
    default:                    return MusicEntity::text(column);
    }
}

std::string CatalogueArtistEntity::text(MusicColumn column) const {
    return column == MusicColumn::Isni ? m_artist.isni : MusicEntity::text(column);
}

std::string CatalogueReleaseEntity::text(MusicColumn column) const {
    switch (column) {
    case MusicColumn::Date: return m_release.releaseDate;
    case MusicColumn::Upc:  return m_release.upc;
    default:                return MusicEntity::text(column);
    }
}

std::string CatalogueRecordingEntity::text(MusicColumn column) const {
    switch (column) {
    case MusicColumn::Isrc:     return m_recording.isrc;
    case MusicColumn::Saved:    return m_library.saved ? "Yes" : "";
    case MusicColumn::Duration: return formatDuration(m_recording.durationMs);
    default:                    return MusicEntity::text(column);
    }
}

} // namespace catalogue
} // namespace app
} // namespace space

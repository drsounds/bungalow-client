#include "app/catalogue/CatalogueEntities.h"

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

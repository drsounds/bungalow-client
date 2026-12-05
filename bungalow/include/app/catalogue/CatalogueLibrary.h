#pragma once

#include "service/MusicCatalogueService.h"

#include <cstdint>
#include <string>

class Database;

namespace space {
class MusicEntityRepository;

namespace app {
namespace catalogue {

/// What the library holds of a catalogue recording. It is matched by ISRC, or
/// for a recording without one by title and credited artists (any case).
struct LibraryState {
    std::int64_t trackId = 0; // a library track of the recording, 0 without one
    std::string  playUri;     // that track's local file, "" without one
    bool         saved = false;
};

LibraryState libraryState(const MusicEntityRepository& library,
                          const service::MusicCatalogueService::Recording& recording);

/// Saves the recording to the library, adding whatever is missing: its
/// artists, the recording and a track. Entries already there are left as they
/// are. Returns the saved track's id, 0 on failure.
std::int64_t saveToLibrary(Database& db, const service::MusicCatalogueService::Recording& recording);

/// Removes the recording's saves. The recording and its tracks stay.
void removeFromLibrary(Database& db, const service::MusicCatalogueService::Recording& recording);

} // namespace catalogue
} // namespace app
} // namespace space

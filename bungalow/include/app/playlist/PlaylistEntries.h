#pragma once

#include "playlist/Playlist.h"

#include <string>
#include <vector>

class Database;

namespace space {
namespace app {
namespace playlists {

/// The playlist entries for URIs dropped or pasted onto a playlist.
///
/// Playlists are shared, so they name music rather than hold files
/// (playlist/PlaylistPolicy.h). A local file (file://…, or a path) becomes
/// the musik: link that names its recording (playlist/MusikRef.h): by ISRC
/// when the file has one, otherwise by artist, album, track number and
/// title. The details come from the library, or from the file's tags when
/// it isn't in the library. Library entries known only by a key of this
/// library (musik:isrc:local:…, musik:upc:local:…, musik:isni:local:…) are
/// named the same way. Each entry also carries the title, artist and
/// duration, so it shows before it is resolved.
///
/// Other URIs pass as they are. Throws std::runtime_error, with a message
/// for the user, for a file that can't be read or named. `db` may be null.
std::vector<playlist::PlaylistItem> entriesForRefs(const std::vector<std::string>& refs, Database* db);

} // namespace playlists
} // namespace app
} // namespace space

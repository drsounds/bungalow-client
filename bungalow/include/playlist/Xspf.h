#pragma once

#include "playlist/Playlist.h"

#include <optional>
#include <string>

namespace space {
namespace playlist {

/// XSPF ("spiff", https://xspf.org/spec), the XML form a playlist takes in
/// a git repository (playlist.xspf):
///
///   <playlist version="1" xmlns="http://xspf.org/ns/0/">
///     <title>name</title> <creator>owner</creator> <annotation>description</annotation>
///     <trackList>
///       <track><location>musik:isrc:…</location><title>…</title>
///              <creator>…</creator><duration>ms</duration></track>
///     </trackList>
///   </playlist>
///
/// A track's <location> is the item's URI, so a track is whatever the
/// client's URI system names. One element per line, so git diffs read well.
namespace xspf {

std::string write(const Playlist& playlist);

/// nullopt when `xml` is not an XSPF playlist. The URI and revision are left
/// empty; tracks without a location are skipped.
std::optional<Playlist> read(const std::string& xml, std::string* error = nullptr);

} // namespace xspf
} // namespace playlist
} // namespace space

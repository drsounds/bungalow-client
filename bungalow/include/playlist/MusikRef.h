#pragma once

#include <string>

namespace space {
namespace playlist {

/// What is known about a recording, e.g. from a local file's tags.
struct MusicMetadata {
    std::string isrc;
    std::string title;
    std::string version;      ///< e.g. "Radio Edit"
    std::string artist;       ///< the credit as written, e.g. "A & B"
    std::string albumArtist;  ///< used when there is no artist
    std::string release;      ///< album name
    int         trackNumber = 0;
};

/// The RFC-0002 musik: link that names the recording, so it can be shared
/// without the file:
///
///   musik:isrc:<ISRC>                                            with a valid ISRC
///   musik:artist:<a>:release:<r>[:track:<n>]:name:<t>[:version:<v>]   with artist and album
///   musik:track?name=<t>[&artist_name=<a>][&release_name=<r>][&version=<v>]  otherwise
///
/// "" without an ISRC or a title.
std::string musikRef(const MusicMetadata& metadata);

/// musik:artist:<a>:release:<r>; "" without both.
std::string musikReleaseRef(const std::string& artist, const std::string& release);
/// musik:artist:<a>; "" without a name.
std::string musikArtistRef(const std::string& artist);

/// `isrc` without separators, upper case (RFC-0002 §4.3).
std::string normalizeIsrc(const std::string& isrc);
/// Whether `isrc` (normalized) is an ISRC: CC XXX YY NNNNN. Library keys
/// such as "local:…" are not.
bool isValidIsrc(const std::string& isrc);

/// Percent-encodes all but the RFC 3986 unreserved characters (RFC-0002 §4.1).
std::string percentEncode(const std::string& text);

} // namespace playlist
} // namespace space

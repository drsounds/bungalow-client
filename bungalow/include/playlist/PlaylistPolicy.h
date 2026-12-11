#pragma once

#include "playlist/Playlist.h"

#include <cstddef>
#include <string>
#include <vector>

namespace space {
namespace playlist {

/// Playlists are shared (git and Radicle repositories, federated links), so
/// they hold only references to works and short metadata, never files: each
/// entry's URI must pass policy::checkShareableUri() (SPContentPolicy.h) and
/// each text policy::checkMetadata().
///
/// Changes are checked before a service applies them (checkChanges()), so
/// nothing else gets in. What comes from elsewhere (a repository, a link, a
/// plugin) is sanitized as it is read, and what is written out is sanitized
/// again, so other people's peer-to-peer links are not shown or passed on.
namespace policy {

constexpr size_t kMaxNameLength = 256;          ///< playlist name
constexpr size_t kMaxTextLength = 1024;         ///< an entry's title or creator, the owner
constexpr size_t kMaxDescriptionLength = 4096;  ///< playlist description
constexpr size_t kMaxMessageLength = 4096;      ///< a revision's message
constexpr size_t kMaxItems = 10000;             ///< entries in one playlist

/// Why `item` can't be in a playlist; empty when it can.
std::string checkItem(const PlaylistItem& item);

/// Throws std::runtime_error, with a message for the user, when a change
/// would put anything but shareable URIs and metadata in a playlist.
void checkChanges(const std::vector<PlaylistChange>& changes, const std::string& message = {});
/// Throws when `name` can't name a playlist.
void checkName(const std::string& name);
/// Throws when `playlist` has more entries than kMaxItems.
void checkSize(const Playlist& playlist);

/// Drops the entries that can't be shared and clears metadata that can't.
/// Returns how many entries were dropped.
size_t sanitize(Playlist& playlist);
/// `refs` without the ones that can't be shared.
std::vector<std::string> shareableRefs(const std::vector<std::string>& refs);
/// `text`, or "" when it can't be shared as metadata of that length.
std::string shareableText(const std::string& text, size_t maxLength);

} // namespace policy
} // namespace playlist
} // namespace space

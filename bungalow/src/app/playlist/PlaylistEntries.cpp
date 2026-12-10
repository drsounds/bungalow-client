#include "app/playlist/PlaylistEntries.h"

#include "playlist/MusikRef.h"
#include "playlist/PlaylistPolicy.h"
#include "playlist/Upsl.h"

#include "AudioImporter.h"
#include "Database.h"

#include <sqlite3.h>

#include <cctype>
#include <filesystem>
#include <optional>
#include <stdexcept>
#include <system_error>

namespace space {
namespace app {
namespace playlists {

namespace {

using playlist::MusicMetadata;
using playlist::PlaylistItem;

constexpr const char* kLocalKey = "local:";

bool startsWith(const std::string& text, const std::string& prefix) {
    return text.compare(0, prefix.size(), prefix) == 0;
}

// A prepared statement, finalized when it goes.
class Query {
public:
    Query(sqlite3* db, const char* sql) {
        if (db && sqlite3_prepare_v2(db, sql, -1, &m_stmt, nullptr) != SQLITE_OK) m_stmt = nullptr;
    }
    ~Query() { sqlite3_finalize(m_stmt); }
    Query(const Query&) = delete;
    Query& operator=(const Query&) = delete;

    Query& text(int index, const std::string& value) {
        if (m_stmt) sqlite3_bind_text(m_stmt, index, value.c_str(), -1, SQLITE_TRANSIENT);
        return *this;
    }
    bool row() { return m_stmt && sqlite3_step(m_stmt) == SQLITE_ROW; }
    std::string column(int index) const {
        const unsigned char* text = sqlite3_column_text(m_stmt, index);
        return text ? reinterpret_cast<const char*>(text) : "";
    }
    int number(int index) const { return sqlite3_column_int(m_stmt, index); }

private:
    sqlite3_stmt* m_stmt = nullptr;
};

// The path of a local file reference, or "" when `ref` is not one.
// "file:///C:/a.mp3", "file://C:\a.mp3", "C:\a.mp3" and "/home/a.mp3" are.
std::string localPath(const std::string& ref) {
    std::string path;
    if (startsWith(ref, "file://")) {
        path = ref.substr(7);
        // file:///C:/x -> C:/x
        if (path.size() >= 3 && path[0] == '/' && std::isalpha(static_cast<unsigned char>(path[1])) && path[2] == ':')
            path.erase(0, 1);
    } else if (startsWith(ref, "file:")) {
        path = ref.substr(5);
    } else if (!ref.empty() && (ref[0] == '/' || ref[0] == '\\' ||
                                (ref.size() >= 3 && std::isalpha(static_cast<unsigned char>(ref[0])) &&
                                 ref[1] == ':' && (ref[2] == '\\' || ref[2] == '/')))) {
        path = ref;
    }
    return path;
}

// The forms a path may have been stored in.
std::vector<std::string> pathCandidates(const std::string& path) {
    std::vector<std::string> candidates = {path};
    const auto add = [&candidates](const std::string& candidate) {
        for (const auto& known : candidates)
            if (known == candidate) return;
        candidates.push_back(candidate);
    };
    const std::string decoded = playlist::percentDecode(path);
    for (const std::string& base : {path, decoded}) {
        add(base);
        std::string forward = base, backward = base;
        for (char& c : forward) if (c == '\\') c = '/';
        for (char& c : backward) if (c == '/') c = '\\';
        add(forward);
        add(backward);
    }
    return candidates;
}

struct Found {
    MusicMetadata metadata;
    int durationMs = 0;
};

// The recording's artists, as one credit.
const char* const kRecordingArtists =
    "(SELECT group_concat(name, ', ') FROM (SELECT a.name FROM recording_artists ra"
    " JOIN artists a ON a.isni = ra.artist_id WHERE ra.recording_id = r.isrc ORDER BY ra.number))";

// A file the library has imported: the tags it was imported with, and the
// track it was matched to, whose details are the user's to edit.
std::optional<Found> fileFromLibrary(sqlite3* db, const std::string& path) {
    const std::string sql = std::string(
        "SELECT af.name, af.version, af.artists, af.album, af.duration,"
        " r.isrc, r.name, r.version, rel.name, t.number, ") + kRecordingArtists +
        " FROM files f JOIN audio_files af ON af.file_id = f.id"
        " LEFT JOIN track_audio_files taf ON taf.audio_file_id = af.id"
        " LEFT JOIN tracks t ON t.id = taf.track_id"
        " LEFT JOIN recordings r ON r.isrc = t.recording_id"
        " LEFT JOIN releases rel ON rel.upc = t.release_id"
        " WHERE f.path = ? LIMIT 1";
    for (const auto& candidate : pathCandidates(path)) {
        Query query(db, sql.c_str());
        query.text(1, candidate);
        if (!query.row()) continue;
        Found found;
        MusicMetadata& m = found.metadata;
        const auto pick = [](const std::string& preferred, const std::string& fallback) {
            return preferred.empty() ? fallback : preferred;
        };
        m.isrc = query.column(5);
        m.title = pick(query.column(6), query.column(0));
        m.version = pick(query.column(7), query.column(1));
        m.artist = pick(query.column(10), query.column(2));
        m.release = pick(query.column(8), query.column(3));
        m.trackNumber = query.number(9);
        found.durationMs = query.number(4);
        return found;
    }
    return std::nullopt;
}

std::optional<Found> fileFromTags(const std::string& path) {
    std::error_code ec;
    if (!std::filesystem::is_regular_file(std::filesystem::u8path(path), ec)) return std::nullopt;
    const AudioFileMetadata tags = AudioImporter::readMetadata(path);
    Found found;
    MusicMetadata& m = found.metadata;
    m.isrc = tags.isrc;
    m.title = tags.title;
    m.version = tags.version;
    m.artist = tags.artists;
    m.albumArtist = tags.albumArtist;
    m.release = tags.album;
    m.trackNumber = tags.trackNumber;
    found.durationMs = tags.duration;
    return found;
}

PlaylistItem itemFor(const Found& found, const std::string& ref) {
    PlaylistItem item(ref);
    std::string title = found.metadata.title;
    if (!found.metadata.version.empty()) title += " (" + found.metadata.version + ")";
    // Shown before the link resolves; tags that can't be shared are left out.
    item.title = playlist::policy::shareableText(title, playlist::policy::kMaxTextLength);
    item.creator = playlist::policy::shareableText(
        found.metadata.artist.empty() ? found.metadata.albumArtist : found.metadata.artist,
        playlist::policy::kMaxTextLength);
    item.durationMs = found.durationMs > 0 ? found.durationMs : 0;
    return item;
}

std::string fileName(const std::string& path) {
    const auto slash = path.find_last_of("/\\");
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

PlaylistItem entryForFile(sqlite3* db, const std::string& path) {
    std::optional<Found> found = db ? fileFromLibrary(db, path) : std::nullopt;
    if (!found) {
        for (const auto& candidate : pathCandidates(path)) {
            found = fileFromTags(candidate);
            if (found) break;
        }
    }
    if (!found)
        throw std::runtime_error("\"" + fileName(path) + "\" could not be found, so it can't be added by its details.");
    const std::string ref = playlist::musikRef(found->metadata);
    if (ref.empty())
        throw std::runtime_error("\"" + fileName(path) +
                                 "\" has no title or ISRC to name it by. Add them to its tags first.");
    return itemFor(*found, ref);
}

// A recording known only by this library's key.
PlaylistItem entryForLocalRecording(sqlite3* db, const std::string& key) {
    const std::string sql = std::string("SELECT r.name, r.version, rel.name, t.number, ") + kRecordingArtists +
                            " FROM recordings r LEFT JOIN tracks t ON t.recording_id = r.isrc"
                            " LEFT JOIN releases rel ON rel.upc = t.release_id WHERE r.isrc = ? LIMIT 1";
    Query query(db, sql.c_str());
    query.text(1, key);
    if (!query.row()) throw std::runtime_error("This recording is not in your library, so it can't be named.");
    Found found;
    found.metadata.title = query.column(0);
    found.metadata.version = query.column(1);
    found.metadata.release = query.column(2);
    found.metadata.trackNumber = query.number(3);
    found.metadata.artist = query.column(4);
    const std::string ref = playlist::musikRef(found.metadata);
    if (ref.empty()) throw std::runtime_error("This recording has no title to name it by.");
    return itemFor(found, ref);
}

// A release known only by this library's key.
PlaylistItem entryForLocalRelease(sqlite3* db, const std::string& key) {
    Query query(db, "SELECT rel.name, (SELECT group_concat(name, ', ') FROM (SELECT a.name FROM release_artists ra"
                    " JOIN artists a ON a.isni = ra.artist_id WHERE ra.release_id = rel.upc ORDER BY ra.number))"
                    " FROM releases rel WHERE rel.upc = ?");
    query.text(1, key);
    if (!query.row()) throw std::runtime_error("This release is not in your library, so it can't be named.");
    const std::string ref = playlist::musikReleaseRef(query.column(1), query.column(0));
    if (ref.empty()) throw std::runtime_error("\"" + query.column(0) + "\" needs an artist to be named by.");
    PlaylistItem item(ref);
    item.title = query.column(0);
    item.creator = query.column(1);
    return item;
}

// An artist known only by this library's key.
PlaylistItem entryForLocalArtist(sqlite3* db, const std::string& key) {
    Query query(db, "SELECT name FROM artists WHERE isni = ?");
    query.text(1, key);
    if (!query.row()) throw std::runtime_error("This artist is not in your library, so they can't be named.");
    const std::string ref = playlist::musikArtistRef(query.column(0));
    if (ref.empty()) throw std::runtime_error("This artist has no name to name them by.");
    PlaylistItem item(ref);
    item.title = query.column(0);
    return item;
}

// The library key of `ref` with `prefix` (e.g. "musik:isrc:"), when it is one of this library's own.
std::string localKey(const std::string& ref, const std::string& prefix) {
    if (!startsWith(ref, prefix)) return {};
    const std::string key = ref.substr(prefix.size());
    return startsWith(key, kLocalKey) ? key : std::string();
}

} // namespace

std::vector<PlaylistItem> entriesForRefs(const std::vector<std::string>& refs, Database* db) {
    sqlite3* handle = db ? db->handle() : nullptr;
    std::vector<PlaylistItem> items;
    items.reserve(refs.size());
    for (const auto& ref : refs) {
        if (const std::string path = localPath(ref); !path.empty()) {
            items.push_back(entryForFile(handle, path));
        } else if (const std::string key = localKey(ref, "musik:isrc:"); !key.empty() && handle) {
            items.push_back(entryForLocalRecording(handle, key));
        } else if (const std::string key = localKey(ref, "musik:upc:"); !key.empty() && handle) {
            items.push_back(entryForLocalRelease(handle, key));
        } else if (const std::string key = localKey(ref, "musik:isni:"); !key.empty() && handle) {
            items.push_back(entryForLocalArtist(handle, key));
        } else {
            items.emplace_back(ref);
        }
    }
    return items;
}

} // namespace playlists
} // namespace app
} // namespace space

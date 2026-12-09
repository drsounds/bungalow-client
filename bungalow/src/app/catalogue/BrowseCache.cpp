#include "app/catalogue/BrowseCache.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace space {
namespace app {
namespace catalogue {
namespace {

constexpr char kMagic[4] = {'B', 'N', 'K', '1'};
constexpr std::uint32_t kVersion = 1;

// ── Binary encoding: little-endian integers, strings as a length and their bytes ──

class Writer {
public:
    void u8(std::uint8_t v) { m_out.push_back(static_cast<char>(v)); }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) m_out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    }
    void u64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) m_out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    }
    void i64(std::int64_t v) { u64(static_cast<std::uint64_t>(v)); }
    void boolean(bool v) { u8(v ? 1 : 0); }
    void str(const std::string& s) {
        u32(static_cast<std::uint32_t>(s.size()));
        m_out += s;
    }
    std::string take() { return std::move(m_out); }

private:
    std::string m_out;
};

class Reader {
public:
    explicit Reader(const std::string& data) : m_data(data) {}

    std::uint8_t u8() {
        need(1);
        return static_cast<std::uint8_t>(m_data[m_at++]);
    }
    std::uint32_t u32() {
        need(4);
        std::uint32_t v = 0;
        for (int i = 0; i < 4; ++i) v |= static_cast<std::uint32_t>(static_cast<std::uint8_t>(m_data[m_at++])) << (8 * i);
        return v;
    }
    std::uint64_t u64() {
        need(8);
        std::uint64_t v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<std::uint64_t>(static_cast<std::uint8_t>(m_data[m_at++])) << (8 * i);
        return v;
    }
    std::int64_t i64() { return static_cast<std::int64_t>(u64()); }
    bool boolean() { return u8() != 0; }
    std::string str() {
        const std::uint32_t size = u32();
        need(size);
        std::string s = m_data.substr(m_at, size);
        m_at += size;
        return s;
    }
    /// A count of items that each take at least @p minimum bytes: a corrupt one fails here
    /// rather than reserving gigabytes.
    std::uint32_t count(std::size_t minimum = 1) {
        const std::uint32_t n = u32();
        if (static_cast<std::uint64_t>(n) * minimum > m_data.size() - m_at) throw std::runtime_error("bad count");
        return n;
    }
    bool done() const { return m_at == m_data.size(); }

private:
    void need(std::size_t n) const {
        if (n > m_data.size() - m_at) throw std::runtime_error("truncated");
    }
    const std::string& m_data;
    std::size_t m_at = 0;
};

using Artist = service::MusicCatalogueService::Artist;
using Release = service::MusicCatalogueService::Release;
using Recording = service::MusicCatalogueService::Recording;

void write(Writer& w, const Artist& a) {
    w.str(a.id);
    w.str(a.isni);
    w.str(a.name);
}
Artist readArtist(Reader& r) {
    Artist a;
    a.id = r.str();
    a.isni = r.str();
    a.name = r.str();
    return a;
}

void write(Writer& w, const Release& x) {
    w.str(x.id);
    w.str(x.upc);
    w.str(x.title);
    w.str(x.artist);
    w.str(x.releaseDate);
    w.str(x.coverArtUri);
}
Release readRelease(Reader& r) {
    Release x;
    x.id = r.str();
    x.upc = r.str();
    x.title = r.str();
    x.artist = r.str();
    x.releaseDate = r.str();
    x.coverArtUri = r.str();
    return x;
}

void write(Writer& w, const Recording& x) {
    w.str(x.id);
    w.str(x.isrc);
    w.str(x.title);
    w.str(x.artist);
    w.u32(static_cast<std::uint32_t>(x.durationMs));
    w.u32(static_cast<std::uint32_t>(x.artists.size()));
    for (const auto& name : x.artists) w.str(name);
}
Recording readRecording(Reader& r) {
    Recording x;
    x.id = r.str();
    x.isrc = r.str();
    x.title = r.str();
    x.artist = r.str();
    x.durationMs = static_cast<int>(r.u32());
    const auto names = r.count(4);
    for (std::uint32_t i = 0; i < names; ++i) x.artists.push_back(r.str());
    return x;
}

void write(Writer& w, const SourceTrack& t) {
    write(w, t.recording);
    w.u32(static_cast<std::uint32_t>(t.number));
    w.i64(t.trackId);
    w.str(t.playUri);
    w.boolean(t.saved);
}
SourceTrack readTrack(Reader& r) {
    SourceTrack t;
    t.recording = readRecording(r);
    t.number = static_cast<int>(r.u32());
    t.trackId = r.i64();
    t.playUri = r.str();
    t.saved = r.boolean();
    return t;
}

void write(Writer& w, const std::vector<SourceTrack>& tracks) {
    w.u32(static_cast<std::uint32_t>(tracks.size()));
    for (const auto& t : tracks) write(w, t);
}
std::vector<SourceTrack> readTracks(Reader& r) {
    std::vector<SourceTrack> tracks;
    const auto n = r.count(8);
    for (std::uint32_t i = 0; i < n; ++i) tracks.push_back(readTrack(r));
    return tracks;
}

void write(Writer& w, const SourceRelease& s) {
    w.str(s.sourceId);
    w.str(s.sourceName);
    w.boolean(s.library);
    w.boolean(s.found);
    w.str(s.error);
    w.str(s.releaseId);
    w.str(s.upc);
    w.str(s.title);
    w.str(s.artist);
    w.str(s.releaseDate);
    w.str(s.coverArt);
    write(w, s.tracks);
}
SourceRelease readSourceRelease(Reader& r) {
    SourceRelease s;
    s.sourceId = r.str();
    s.sourceName = r.str();
    s.library = r.boolean();
    s.found = r.boolean();
    s.error = r.str();
    s.releaseId = r.str();
    s.upc = r.str();
    s.title = r.str();
    s.artist = r.str();
    s.releaseDate = r.str();
    s.coverArt = r.str();
    s.tracks = readTracks(r);
    return s;
}

void write(Writer& w, const std::vector<SourceRelease>& all) {
    w.u32(static_cast<std::uint32_t>(all.size()));
    for (const auto& s : all) write(w, s);
}
std::vector<SourceRelease> readSourceReleases(Reader& r) {
    std::vector<SourceRelease> all;
    const auto n = r.count(8);
    for (std::uint32_t i = 0; i < n; ++i) all.push_back(readSourceRelease(r));
    return all;
}

void write(Writer& w, const ArtistSource& s) {
    w.str(s.sourceId);
    w.str(s.sourceName);
    w.boolean(s.library);
    w.boolean(s.found);
    w.str(s.error);
    w.str(s.artistName);
    w.str(s.isni);
    w.str(s.artistId);
    write(w, s.releases);
}
ArtistSource readArtistSource(Reader& r) {
    ArtistSource s;
    s.sourceId = r.str();
    s.sourceName = r.str();
    s.library = r.boolean();
    s.found = r.boolean();
    s.error = r.str();
    s.artistName = r.str();
    s.isni = r.str();
    s.artistId = r.str();
    s.releases = readSourceReleases(r);
    return s;
}

} // namespace

BrowseCache& BrowseCache::instance() {
    static BrowseCache cache;
    return cache;
}

// ── The store ────────────────────────────────────────────────────────────────

void BrowseCache::open(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_path = path;
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) return;
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    try {
        Reader r(data);
        for (char expected : kMagic)
            if (static_cast<char>(r.u8()) != expected) return;
        if (r.u32() != kVersion) return;
        const auto n = r.count(16);
        std::map<std::string, Entry> loaded;
        for (std::uint32_t i = 0; i < n; ++i) {
            std::string key = r.str();
            Entry entry;
            entry.stamp = r.u64();
            entry.blob = r.str();
            loaded[std::move(key)] = std::move(entry);
        }
        // What the file held comes before what this run has stored, so it is evicted first.
        const std::uint64_t base = m_stamp;
        std::uint64_t highest = 0;
        for (auto& [key, entry] : loaded) highest = std::max(highest, entry.stamp);
        for (auto& [key, entry] : m_entries) entry.stamp += highest;
        for (auto& [key, entry] : loaded)
            if (!m_entries.count(key)) m_entries[key] = std::move(entry);
        m_stamp = base + highest;
    } catch (const std::exception&) {
        // A damaged file is the same as none; the next save replaces it.
    }
}

void BrowseCache::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_entries.clear();
    if (!m_path.empty()) {
        std::error_code ec;
        std::filesystem::remove(std::filesystem::u8path(m_path), ec);
    }
}

std::size_t BrowseCache::size() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_entries.size();
}

std::optional<std::string> BrowseCache::find(const std::string& key) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto found = m_entries.find(key);
    if (found == m_entries.end()) return std::nullopt;
    return found->second.blob;
}

void BrowseCache::put(const std::string& key, std::string blob) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Entry& entry = m_entries[key];
    entry.blob = std::move(blob);
    entry.stamp = ++m_stamp;
    while (m_entries.size() > kMaxEntries) {
        const auto oldest = std::min_element(m_entries.begin(), m_entries.end(), [](const auto& a, const auto& b) {
            return a.second.stamp < b.second.stamp;
        });
        m_entries.erase(oldest);
    }
    save();
}

void BrowseCache::save() const {
    if (m_path.empty()) return;
    Writer w;
    for (char c : kMagic) w.u8(static_cast<std::uint8_t>(c));
    w.u32(kVersion);
    w.u32(static_cast<std::uint32_t>(m_entries.size()));
    for (const auto& [key, entry] : m_entries) {
        w.str(key);
        w.u64(entry.stamp);
        w.str(entry.blob);
    }
    const std::string bytes = w.take();

    // Written beside the file and moved over it, so a crash leaves the old one whole.
    const std::filesystem::path target = std::filesystem::u8path(m_path);
    std::filesystem::path temp = target;
    temp += ".tmp";
    {
        std::ofstream out(temp, std::ios::binary | std::ios::trunc);
        if (!out) return;
        out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        if (!out) return;
    }
    std::error_code ec;
    std::filesystem::rename(temp, target, ec);
    if (ec) std::filesystem::remove(temp, ec);
}

// ── Typed access ─────────────────────────────────────────────────────────────

std::optional<CatalogueResults> BrowseCache::page(const std::string& key) const {
    const auto blob = find("page:" + key);
    if (!blob) return std::nullopt;
    try {
        Reader r(*blob);
        CatalogueResults results;
        auto n = r.count(12);
        for (std::uint32_t i = 0; i < n; ++i) results.artists.push_back(readArtist(r));
        n = r.count(24);
        for (std::uint32_t i = 0; i < n; ++i) results.releases.push_back(readRelease(r));
        n = r.count(20);
        for (std::uint32_t i = 0; i < n; ++i) results.recordings.push_back(readRecording(r));
        if (!r.done()) return std::nullopt;
        return results;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

void BrowseCache::storePage(const std::string& key, const CatalogueResults& results) {
    Writer w;
    w.u32(static_cast<std::uint32_t>(results.artists.size()));
    for (const auto& a : results.artists) write(w, a);
    w.u32(static_cast<std::uint32_t>(results.releases.size()));
    for (const auto& x : results.releases) write(w, x);
    w.u32(static_cast<std::uint32_t>(results.recordings.size()));
    for (const auto& x : results.recordings) write(w, x);
    put("page:" + key, w.take());
}

std::optional<std::vector<SourceRelease>> BrowseCache::release(const std::string& key) const {
    const auto blob = find("release:" + key);
    if (!blob) return std::nullopt;
    try {
        Reader r(*blob);
        auto all = readSourceReleases(r);
        if (!r.done()) return std::nullopt;
        return all;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

void BrowseCache::storeRelease(const std::string& key, const std::vector<SourceRelease>& answers) {
    Writer w;
    write(w, answers);
    put("release:" + key, w.take());
}

std::optional<CachedArtist> BrowseCache::artist(const std::string& key) const {
    const auto blob = find("artist:" + key);
    if (!blob) return std::nullopt;
    try {
        Reader r(*blob);
        CachedArtist cached;
        auto n = r.count(8);
        for (std::uint32_t i = 0; i < n; ++i) cached.answers.push_back(readArtistSource(r));
        n = r.count(8);
        for (std::uint32_t i = 0; i < n; ++i) {
            std::string trackKey = r.str();
            cached.tracklists[std::move(trackKey)] = readTracks(r);
        }
        if (!r.done()) return std::nullopt;
        return cached;
    } catch (const std::exception&) {
        return std::nullopt;
    }
}

void BrowseCache::storeArtist(const std::string& key, const CachedArtist& artist) {
    Writer w;
    w.u32(static_cast<std::uint32_t>(artist.answers.size()));
    for (const auto& s : artist.answers) write(w, s);
    w.u32(static_cast<std::uint32_t>(artist.tracklists.size()));
    for (const auto& [trackKey, tracks] : artist.tracklists) {
        w.str(trackKey);
        write(w, tracks);
    }
    put("artist:" + key, w.take());
}

} // namespace catalogue
} // namespace app
} // namespace space

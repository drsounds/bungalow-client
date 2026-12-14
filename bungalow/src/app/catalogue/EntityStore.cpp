#include "app/catalogue/EntityStore.h"

#include "app/library/EntityLinks.h"
#include "search/SearchGrouping.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>

namespace space {
namespace app {
namespace catalogue {
namespace {

// ── Identifiers ──────────────────────────────────────────────────────────────

/// @p value without the characters of @p separators, upper case.
std::string compact(const std::string& value, const char* separators) {
    std::string out;
    for (char c : value)
        if (!std::strchr(separators, c)) out += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

bool alnumOfLength(const std::string& value, std::size_t length) {
    return value.size() == length &&
           std::all_of(value.begin(), value.end(), [](unsigned char c) { return std::isalnum(c); });
}

std::string normalizeUpc(const std::string& value) {
    std::string digits = compact(value, " -");
    if (digits.empty() ||
        !std::all_of(digits.begin(), digits.end(), [](unsigned char c) { return std::isdigit(c); }))
        return value;
    // UPC-A, EAN-13 and GTIN-14 differ by leading zeros only.
    while (digits.size() > 12 && digits.front() == '0') digits.erase(digits.begin());
    return digits;
}

std::string sourceKey(const std::string& sourceId, const char* kind, const std::string& id) {
    return "musik:source:" + links::percentEncode(sourceId) + ":" + kind + ":" + links::percentEncode(id);
}

std::string releaseKey(const SourceRelease& copy) {
    if (!copy.upc.empty()) return normalizeUri(links::releaseUri(copy.upc));
    return sourceKey(copy.sourceId, "release", copy.releaseId.empty() ? copy.title : copy.releaseId);
}

// What tells a source's copies of one entity apart.
std::string identity(const service::MusicCatalogueService::Release& x) {
    return x.id.empty() ? x.upc + "|" + x.title : x.id;
}
std::string identity(const service::MusicCatalogueService::Recording& x) {
    return x.id.empty() ? x.isrc + "|" + x.title : x.id;
}
std::string identity(const service::MusicCatalogueService::Artist& x) {
    return x.id.empty() ? x.isni + "|" + x.name : x.id;
}

/// Takes what @p from says; what it leaves out stays.
void keep(std::string& into, const std::string& from) {
    if (!from.empty()) into = from;
}

template <class Copy>
Copy* copyOf(std::vector<Copy>& copies, const std::string& sourceId, const std::string& id) {
    for (auto& copy : copies)
        if (copy.sourceId == sourceId && identity(copy.data) == id) return &copy;
    return nullptr;
}

// ── Binary encoding: little-endian integers, strings as a length and their bytes ──

constexpr char kMagic[4] = {'B', 'N', 'K', '1'};
constexpr std::uint32_t kVersion = 2;

class Writer {
public:
    void u8(std::uint8_t v) { m_out.push_back(static_cast<char>(v)); }
    void u32(std::uint32_t v) {
        for (int i = 0; i < 4; ++i) m_out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    }
    void u64(std::uint64_t v) {
        for (int i = 0; i < 8; ++i) m_out.push_back(static_cast<char>((v >> (8 * i)) & 0xff));
    }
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
    bool boolean() { return u8() != 0; }
    std::string str() {
        const std::uint32_t size = u32();
        need(size);
        std::string s = m_data.substr(m_at, size);
        m_at += size;
        return s;
    }
    /// A count of items that each take at least a byte: a corrupt one fails here rather than
    /// reserving gigabytes.
    std::uint32_t count() {
        const std::uint32_t n = u32();
        need(n);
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

template <class T, class Write>
void writeList(Writer& w, const std::vector<T>& list, Write write) {
    w.u32(static_cast<std::uint32_t>(list.size()));
    for (const auto& item : list) write(item);
}

template <class T, class Read>
std::vector<T> readList(Reader& r, Read read) {
    std::vector<T> list;
    const auto n = r.count();
    for (std::uint32_t i = 0; i < n; ++i) list.push_back(read());
    return list;
}

template <class Table, class Write>
void writeTable(Writer& w, const Table& table, Write write) {
    w.u32(static_cast<std::uint32_t>(table.size()));
    for (const auto& [key, slot] : table) {
        w.str(key);
        w.u64(slot.stamp);
        write(slot.value);
    }
}

template <class Table, class Read>
Table readTable(Reader& r, Read read) {
    Table table;
    const auto n = r.count();
    for (std::uint32_t i = 0; i < n; ++i) {
        const std::string key = r.str();
        auto& slot = table[key];
        slot.stamp = r.u64();
        slot.value = read();
    }
    return table;
}

} // namespace

std::string normalizeUri(const std::string& uri) {
    std::string text = uri.rfind("bungalow:", 0) == 0 ? "musik:" + uri.substr(9) : uri;
    if (text.rfind("musik:", 0) != 0) return text;
    const std::size_t colon = text.find(':', 6);
    if (colon == std::string::npos) return text;
    std::string kind = text.substr(6, colon - 6);
    std::string value = text.substr(colon + 1);
    value = value.substr(0, value.find_first_of("?#"));
    const auto first = value.find_first_not_of(" \t");
    value = first == std::string::npos ? "" : value.substr(first, value.find_last_not_of(" \t") - first + 1);

    if (kind == "upc") {
        value = normalizeUpc(value);
    } else if (kind == "isrc") {
        const std::string code = compact(value, " -");
        if (alnumOfLength(code, 12)) value = code;
    } else if (kind == "iswc") {
        const std::string code = compact(value, " -.");
        if (alnumOfLength(code, 11)) value = code;
    } else if (kind == "isni") {
        const std::string code = compact(value, " -");
        if (alnumOfLength(code, 16)) value = code;
    } else if (kind == "mbid" || kind == "musicbrainz") {
        kind = "mbid";
        for (char& c : value) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    } else if (kind == "artist" && value.find(':') == std::string::npos) {
        value = links::percentEncode(search::normalizeName(links::percentDecode(value)));
    }
    return "musik:" + kind + ":" + value;
}

EntityStore& EntityStore::instance() {
    static EntityStore store;
    return store;
}

// ── Writing entities (the mutex held) ────────────────────────────────────────

template <class T>
T& EntityStore::touch(Table<T>& table, const std::string& key) {
    auto& slot = table[key];
    slot.stamp = ++m_stamp;
    return slot.value;
}

template <class T>
void EntityStore::trim(Table<T>& table, std::size_t limit) {
    if (table.size() <= limit) return;
    std::vector<std::uint64_t> stamps;
    stamps.reserve(table.size());
    for (const auto& [key, slot] : table) stamps.push_back(slot.stamp);
    const auto first = stamps.begin() + static_cast<std::ptrdiff_t>(table.size() - limit);
    std::nth_element(stamps.begin(), first, stamps.end());
    const std::uint64_t oldestKept = *first;
    for (auto it = table.begin(); it != table.end();)
        it = it->second.stamp < oldestKept ? table.erase(it) : std::next(it);
}

EntityStore::Ref EntityStore::putRecording(const std::string& sourceId, const Recording& recording,
                                           const std::string& fallbackKey) {
    const std::string key = !recording.isrc.empty() ? normalizeUri("musik:isrc:" + recording.isrc)
                            : !recording.id.empty() ? sourceKey(sourceId, "recording", recording.id)
                                                    : fallbackKey;
    auto& copies = touch(m_recordings, key);
    Ref ref{key, sourceId, identity(recording)};
    if (RecordingCopy* copy = copyOf(copies, sourceId, ref.id)) {
        keep(copy->data.isrc, recording.isrc);
        keep(copy->data.title, recording.title);
        keep(copy->data.artist, recording.artist);
        if (recording.durationMs > 0) copy->data.durationMs = recording.durationMs;
        if (!recording.artists.empty()) copy->data.artists = recording.artists;
    } else {
        copies.push_back({sourceId, recording});
    }
    return ref;
}

EntityStore::Ref EntityStore::putRelease(const std::string& key, const SourceRelease& copy, bool direct) {
    const Release data{copy.releaseId, copy.upc, copy.title, copy.artist, copy.releaseDate, copy.coverArt};
    std::vector<Ref> tracks;
    for (std::size_t i = 0; i < copy.tracks.size(); ++i) {
        const SourceTrack& track = copy.tracks[i];
        Ref ref = putRecording(copy.sourceId, track.recording,
                               sourceKey(copy.sourceId, "track", key + ":" + std::to_string(i)));
        ref.number = track.number;
        tracks.push_back(std::move(ref));
    }

    auto& copies = touch(m_releases, key);
    if (direct)
        for (auto& other : copies)
            if (other.sourceId == copy.sourceId) other.direct = false;
    ReleaseCopy* known = copyOf(copies, copy.sourceId, identity(data));
    if (!known) {
        copies.push_back({copy.sourceId, copy.sourceName, data});
        known = &copies.back();
    } else {
        keep(known->data.upc, data.upc);
        keep(known->data.title, data.title);
        keep(known->data.artist, data.artist);
        keep(known->data.releaseDate, data.releaseDate);
        keep(known->data.coverArtUri, data.coverArtUri);
    }
    keep(known->sourceName, copy.sourceName);
    (direct ? known->direct : known->listed) = true;
    if (!tracks.empty()) known->tracks = std::move(tracks);
    return {key, copy.sourceId, identity(data)};
}

EntityStore::Ref EntityStore::putArtist(const std::string& sourceId, const Artist& artist) {
    const std::string key = !artist.isni.empty()
                                ? normalizeUri("musik:isni:" + artist.isni)
                                : sourceKey(sourceId, "artist", artist.id.empty() ? artist.name : artist.id);
    auto& copies = touch(m_artists, key);
    Ref ref{key, sourceId, identity(artist)};
    if (ArtistCopy* copy = copyOf(copies, sourceId, ref.id)) {
        keep(copy->data.isni, artist.isni);
        keep(copy->data.name, artist.name);
    } else {
        copies.push_back({sourceId, artist});
    }
    return ref;
}

void EntityStore::commit() {
    trim(m_releases, kMaxReleases);
    trim(m_recordings, kMaxRecordings);
    trim(m_artists, kMaxArtists);
    trim(m_listings, kMaxListings);
    trim(m_pages, kMaxPages);
    if (m_path.empty()) return;

    // Written beside the file and moved over it, so a crash leaves the old one whole.
    const std::string bytes = encode();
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

// ── Reading entities (the mutex held) ────────────────────────────────────────

const EntityStore::Recording* EntityStore::find(const Ref& ref) const {
    const auto found = m_recordings.find(ref.key);
    if (found == m_recordings.end()) return nullptr;
    for (const auto& copy : found->second.value)
        if (copy.sourceId == ref.sourceId && identity(copy.data) == ref.id) return &copy.data;
    return nullptr;
}

SourceRelease EntityStore::toSource(const ReleaseCopy& copy) const {
    SourceRelease source;
    source.sourceId = copy.sourceId;
    source.sourceName = copy.sourceName;
    source.found = true;
    source.releaseId = copy.data.id;
    source.upc = copy.data.upc;
    source.title = copy.data.title;
    source.artist = copy.data.artist;
    source.releaseDate = copy.data.releaseDate;
    source.coverArt = copy.data.coverArtUri;
    for (const Ref& ref : copy.tracks) {
        const Recording* recording = find(ref);
        if (!recording) continue;
        SourceTrack track;
        track.recording = *recording;
        track.number = ref.number;
        source.tracks.push_back(std::move(track));
    }
    return source;
}

// ── Releases and recordings ──────────────────────────────────────────────────

void EntityStore::storeListedRelease(const SourceRelease& copy) {
    if (copy.library) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    putRelease(releaseKey(copy), copy, false);
    commit();
}

void EntityStore::storeRelease(const std::string& uri, const SourceRelease& answer) {
    if (answer.library || !answer.error.empty()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    const std::string key = normalizeUri(uri);
    if (answer.found) {
        putRelease(key, answer, true);
    } else {
        const auto found = m_releases.find(key);
        if (found == m_releases.end()) return;
        auto& copies = found->second.value;
        copies.erase(std::remove_if(copies.begin(), copies.end(),
                                    [&](const ReleaseCopy& c) { return c.sourceId == answer.sourceId && !c.listed; }),
                     copies.end());
        for (auto& copy : copies)
            if (copy.sourceId == answer.sourceId) copy.direct = false;
    }
    commit();
}

std::vector<SourceRelease> EntityStore::release(const std::string& uri) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto found = m_releases.find(normalizeUri(uri));
    if (found == m_releases.end()) return {};
    // One copy a source: what it gave when asked, else one with tracks, else the first.
    const auto rank = [](const ReleaseCopy& c) { return c.direct ? 2 : c.tracks.empty() ? 0 : 1; };
    std::vector<const ReleaseCopy*> best;
    for (const auto& copy : found->second.value) {
        const auto same = std::find_if(best.begin(), best.end(),
                                       [&](const ReleaseCopy* c) { return c->sourceId == copy.sourceId; });
        if (same == best.end()) best.push_back(&copy);
        else if (rank(copy) > rank(**same)) *same = &copy;
    }
    std::vector<SourceRelease> sources;
    for (const ReleaseCopy* copy : best) sources.push_back(toSource(*copy));
    return sources;
}

std::optional<SourceRelease> EntityStore::releaseById(const std::string& sourceId,
                                                      const std::string& releaseId) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [key, slot] : m_releases)
        for (const auto& copy : slot.value)
            if (copy.sourceId == sourceId && copy.data.id == releaseId) return toSource(copy);
    return std::nullopt;
}

std::vector<service::MusicCatalogueService::Recording> EntityStore::recording(const std::string& uri) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<Recording> result;
    const auto found = m_recordings.find(normalizeUri(uri));
    if (found == m_recordings.end()) return result;
    for (const auto& copy : found->second.value) result.push_back(copy.data);
    return result;
}

// ── Artists ──────────────────────────────────────────────────────────────────

void EntityStore::storeArtist(const std::string& uri, const ArtistSource& answer) {
    if (answer.library || !answer.error.empty()) return;
    std::lock_guard<std::mutex> lock(m_mutex);
    Listing listing{answer.sourceId,   answer.sourceName, answer.found,
                    answer.artistName, answer.isni,       answer.artistId, {}};
    for (SourceRelease copy : answer.releases) {
        copy.sourceId = answer.sourceId;
        copy.sourceName = answer.sourceName;
        listing.releases.push_back(putRelease(releaseKey(copy), copy, false));
    }
    if (!answer.artistName.empty()) putArtist(answer.sourceId, {answer.artistId, answer.isni, answer.artistName});

    auto& listings = touch(m_listings, normalizeUri(uri));
    const auto old = std::find_if(listings.begin(), listings.end(),
                                  [&](const Listing& l) { return l.sourceId == answer.sourceId; });
    if (old == listings.end()) listings.push_back(std::move(listing));
    else *old = std::move(listing);
    commit();
}

std::vector<ArtistSource> EntityStore::artist(const std::string& uri) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<ArtistSource> result;
    const auto found = m_listings.find(normalizeUri(uri));
    if (found == m_listings.end()) return result;
    for (const auto& listing : found->second.value) {
        ArtistSource source;
        source.sourceId = listing.sourceId;
        source.sourceName = listing.sourceName;
        source.found = listing.found;
        source.artistName = listing.artistName;
        source.isni = listing.isni;
        source.artistId = listing.artistId;
        for (const Ref& ref : listing.releases) {
            const auto entity = m_releases.find(ref.key);
            if (entity == m_releases.end()) continue;
            for (const auto& copy : entity->second.value)
                if (copy.sourceId == ref.sourceId && identity(copy.data) == ref.id) {
                    source.releases.push_back(toSource(copy));
                    break;
                }
        }
        result.push_back(std::move(source));
    }
    return result;
}

std::vector<ArtistSource> EntityStore::releasesByCredit(const std::string& name) const {
    const std::string wanted = search::normalizeName(name);
    std::vector<ArtistSource> result;
    if (wanted.empty()) return result;
    const auto credits = [&](const std::string& credit) {
        if (search::normalizeName(credit) == wanted) return true;
        for (const auto& one : links::splitCredit(credit))
            if (search::normalizeName(one) == wanted) return true;
        return false;
    };
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& [key, slot] : m_releases) {
        for (const auto& copy : slot.value) {
            if (!credits(copy.data.artist)) continue;
            auto source = std::find_if(result.begin(), result.end(),
                                       [&](const ArtistSource& s) { return s.sourceId == copy.sourceId; });
            if (source == result.end()) {
                result.emplace_back();
                source = std::prev(result.end());
                source->sourceId = copy.sourceId;
                source->sourceName = copy.sourceName;
                source->found = true;
            }
            source->releases.push_back(toSource(copy));
        }
    }
    return result;
}

// ── Catalogue pages ──────────────────────────────────────────────────────────

void EntityStore::storePage(const std::string& key, const std::string& sourceId, const std::string& sourceName,
                            const CatalogueResults& results) {
    std::lock_guard<std::mutex> lock(m_mutex);
    Page page;
    for (const auto& artist : results.artists) page.artists.push_back(putArtist(sourceId, artist));
    for (const auto& release : results.releases) {
        SourceRelease copy;
        copy.sourceId = sourceId;
        copy.sourceName = sourceName;
        copy.releaseId = release.id;
        copy.upc = release.upc;
        copy.title = release.title;
        copy.artist = release.artist;
        copy.releaseDate = release.releaseDate;
        copy.coverArt = release.coverArtUri;
        page.releases.push_back(putRelease(releaseKey(copy), copy, false));
    }
    for (std::size_t i = 0; i < results.recordings.size(); ++i)
        page.recordings.push_back(putRecording(sourceId, results.recordings[i],
                                               sourceKey(sourceId, "row", key + ":" + std::to_string(i))));
    touch(m_pages, key) = std::move(page);
    commit();
}

std::optional<CatalogueResults> EntityStore::page(const std::string& key) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    const auto found = m_pages.find(key);
    if (found == m_pages.end()) return std::nullopt;
    const Page& page = found->second.value;
    CatalogueResults results;
    for (const Ref& ref : page.artists) {
        const auto entity = m_artists.find(ref.key);
        if (entity == m_artists.end()) continue;
        for (const auto& copy : entity->second.value)
            if (copy.sourceId == ref.sourceId && identity(copy.data) == ref.id) {
                results.artists.push_back(copy.data);
                break;
            }
    }
    for (const Ref& ref : page.releases) {
        const auto entity = m_releases.find(ref.key);
        if (entity == m_releases.end()) continue;
        for (const auto& copy : entity->second.value)
            if (copy.sourceId == ref.sourceId && identity(copy.data) == ref.id) {
                results.releases.push_back(copy.data);
                break;
            }
    }
    for (const Ref& ref : page.recordings)
        if (const Recording* recording = find(ref)) results.recordings.push_back(*recording);
    return results;
}

std::size_t EntityStore::size() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_releases.size() + m_recordings.size() + m_artists.size() + m_listings.size() + m_pages.size();
}

// ── The file ─────────────────────────────────────────────────────────────────

void EntityStore::open(const std::string& path) {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_path = path;
    std::ifstream in(std::filesystem::u8path(path), std::ios::binary);
    if (!in) return;
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    try {
        decode(data);
    } catch (const std::exception&) {
        // A damaged file is the same as none; the next save replaces it.
    }
}

void EntityStore::clear() {
    std::lock_guard<std::mutex> lock(m_mutex);
    m_releases.clear();
    m_recordings.clear();
    m_artists.clear();
    m_listings.clear();
    m_pages.clear();
    if (!m_path.empty()) {
        std::error_code ec;
        std::filesystem::remove(std::filesystem::u8path(m_path), ec);
    }
}

std::string EntityStore::encode() const {
    Writer w;
    for (char c : kMagic) w.u8(static_cast<std::uint8_t>(c));
    w.u32(kVersion);
    w.u64(m_stamp);
    const auto ref = [&](const Ref& x) {
        w.str(x.key);
        w.str(x.sourceId);
        w.str(x.id);
        w.u32(static_cast<std::uint32_t>(x.number));
    };
    const auto refs = [&](const std::vector<Ref>& list) { writeList(w, list, ref); };

    writeTable(w, m_releases, [&](const std::vector<ReleaseCopy>& copies) {
        writeList(w, copies, [&](const ReleaseCopy& c) {
            w.str(c.sourceId);
            w.str(c.sourceName);
            w.str(c.data.id);
            w.str(c.data.upc);
            w.str(c.data.title);
            w.str(c.data.artist);
            w.str(c.data.releaseDate);
            w.str(c.data.coverArtUri);
            w.boolean(c.listed);
            w.boolean(c.direct);
            refs(c.tracks);
        });
    });
    writeTable(w, m_recordings, [&](const std::vector<RecordingCopy>& copies) {
        writeList(w, copies, [&](const RecordingCopy& c) {
            w.str(c.sourceId);
            w.str(c.data.id);
            w.str(c.data.isrc);
            w.str(c.data.title);
            w.str(c.data.artist);
            w.u32(static_cast<std::uint32_t>(c.data.durationMs));
            writeList(w, c.data.artists, [&](const std::string& name) { w.str(name); });
        });
    });
    writeTable(w, m_artists, [&](const std::vector<ArtistCopy>& copies) {
        writeList(w, copies, [&](const ArtistCopy& c) {
            w.str(c.sourceId);
            w.str(c.data.id);
            w.str(c.data.isni);
            w.str(c.data.name);
        });
    });
    writeTable(w, m_listings, [&](const std::vector<Listing>& listings) {
        writeList(w, listings, [&](const Listing& l) {
            w.str(l.sourceId);
            w.str(l.sourceName);
            w.boolean(l.found);
            w.str(l.artistName);
            w.str(l.isni);
            w.str(l.artistId);
            refs(l.releases);
        });
    });
    writeTable(w, m_pages, [&](const Page& page) {
        refs(page.artists);
        refs(page.releases);
        refs(page.recordings);
    });
    return w.take();
}

void EntityStore::decode(const std::string& data) {
    Reader r(data);
    for (char expected : kMagic)
        if (static_cast<char>(r.u8()) != expected) return;
    if (r.u32() != kVersion) return;
    const std::uint64_t highest = r.u64();
    const auto ref = [&] {
        Ref x;
        x.key = r.str();
        x.sourceId = r.str();
        x.id = r.str();
        x.number = static_cast<int>(r.u32());
        return x;
    };
    const auto refs = [&] { return readList<Ref>(r, ref); };

    auto releases = readTable<Table<std::vector<ReleaseCopy>>>(r, [&] {
        return readList<ReleaseCopy>(r, [&] {
            ReleaseCopy c;
            c.sourceId = r.str();
            c.sourceName = r.str();
            c.data.id = r.str();
            c.data.upc = r.str();
            c.data.title = r.str();
            c.data.artist = r.str();
            c.data.releaseDate = r.str();
            c.data.coverArtUri = r.str();
            c.listed = r.boolean();
            c.direct = r.boolean();
            c.tracks = refs();
            return c;
        });
    });
    auto recordings = readTable<Table<std::vector<RecordingCopy>>>(r, [&] {
        return readList<RecordingCopy>(r, [&] {
            RecordingCopy c;
            c.sourceId = r.str();
            c.data.id = r.str();
            c.data.isrc = r.str();
            c.data.title = r.str();
            c.data.artist = r.str();
            c.data.durationMs = static_cast<int>(r.u32());
            c.data.artists = readList<std::string>(r, [&] { return r.str(); });
            return c;
        });
    });
    auto artists = readTable<Table<std::vector<ArtistCopy>>>(r, [&] {
        return readList<ArtistCopy>(r, [&] {
            ArtistCopy c;
            c.sourceId = r.str();
            c.data.id = r.str();
            c.data.isni = r.str();
            c.data.name = r.str();
            return c;
        });
    });
    auto listings = readTable<Table<std::vector<Listing>>>(r, [&] {
        return readList<Listing>(r, [&] {
            Listing l;
            l.sourceId = r.str();
            l.sourceName = r.str();
            l.found = r.boolean();
            l.artistName = r.str();
            l.isni = r.str();
            l.artistId = r.str();
            l.releases = refs();
            return l;
        });
    });
    auto pages = readTable<Table<Page>>(r, [&] {
        Page page;
        page.artists = refs();
        page.releases = refs();
        page.recordings = refs();
        return page;
    });
    if (!r.done()) return;

    // What this run has stored is newer than the file: it keeps its place and is evicted last.
    const auto merge = [&](auto& into, auto& loaded) {
        for (auto& [key, slot] : into) slot.stamp += highest;
        into.merge(loaded);
    };
    merge(m_releases, releases);
    merge(m_recordings, recordings);
    merge(m_artists, artists);
    merge(m_listings, listings);
    merge(m_pages, pages);
    m_stamp += highest;
}

} // namespace catalogue
} // namespace app
} // namespace space

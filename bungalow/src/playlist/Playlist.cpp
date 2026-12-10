#include "playlist/Playlist.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <limits>
#include <stdexcept>

namespace space {
namespace playlist {

using Kind = PlaylistChange::Kind;

std::vector<std::string> Playlist::refs() const {
    std::vector<std::string> out;
    out.reserve(items.size());
    for (const auto& item : items) out.push_back(item.uri);
    return out;
}

PlaylistChange PlaylistChange::rename(std::string name) {
    PlaylistChange c;
    c.kind = Kind::Rename;
    c.text = std::move(name);
    return c;
}

PlaylistChange PlaylistChange::describe(std::string description) {
    PlaylistChange c;
    c.kind = Kind::Describe;
    c.text = std::move(description);
    return c;
}

PlaylistChange PlaylistChange::insert(int position, std::vector<PlaylistItem> items) {
    PlaylistChange c;
    c.kind = Kind::Insert;
    c.position = position;
    c.items = std::move(items);
    return c;
}

PlaylistChange PlaylistChange::remove(int position, int count) {
    PlaylistChange c;
    c.kind = Kind::Remove;
    c.position = position;
    c.count = count;
    return c;
}

PlaylistChange PlaylistChange::move(int position, int count, int destination) {
    PlaylistChange c;
    c.kind = Kind::Move;
    c.position = position;
    c.count = count;
    c.destination = destination;
    return c;
}

bool PlaylistChange::operator==(const PlaylistChange& o) const {
    if (kind != o.kind) return false;
    switch (kind) {
    case Kind::Rename:
    case Kind::Describe: return text == o.text;
    case Kind::Insert:   return position == o.position && items == o.items;
    case Kind::Remove:   return position == o.position && count == o.count;
    case Kind::Move:     return position == o.position && count == o.count && destination == o.destination;
    }
    return false;
}

// ── Applying ────────────────────────────────────────────────────────────────

namespace {

// Whether a removal or move that names its items finds them where it says.
bool meantAt(const std::vector<PlaylistItem>& items, const PlaylistChange& change) {
    if (change.items.empty()) return true;
    if (static_cast<int>(change.items.size()) != change.count) return false;
    for (int i = 0; i < change.count; ++i)
        if (items[change.position + i].uri != change.items[i].uri) return false;
    return true;
}

} // namespace

bool applyChange(Playlist& playlist, const PlaylistChange& change) {
    auto& items = playlist.items;
    const int size = static_cast<int>(items.size());
    switch (change.kind) {
    case Kind::Rename:
        playlist.name = change.text;
        return true;
    case Kind::Describe:
        playlist.description = change.text;
        return true;
    case Kind::Insert:
        if (change.position < 0 || change.position > size) return false;
        items.insert(items.begin() + change.position, change.items.begin(), change.items.end());
        return true;
    case Kind::Remove:
        if (change.count < 0 || change.position < 0 || change.position + change.count > size) return false;
        if (!meantAt(items, change)) return false;
        items.erase(items.begin() + change.position, items.begin() + change.position + change.count);
        return true;
    case Kind::Move: {
        if (change.count < 0 || change.position < 0 || change.position + change.count > size) return false;
        if (change.destination < 0 || change.destination > size - change.count) return false;
        if (!meantAt(items, change)) return false;
        std::vector<PlaylistItem> block(items.begin() + change.position,
                                        items.begin() + change.position + change.count);
        items.erase(items.begin() + change.position, items.begin() + change.position + change.count);
        items.insert(items.begin() + change.destination, block.begin(), block.end());
        return true;
    }
    }
    return false;
}

bool applyChanges(Playlist& playlist, const std::vector<PlaylistChange>& changes) {
    Playlist working = playlist;
    for (const auto& change : changes)
        if (!applyChange(working, change)) return false;
    playlist = std::move(working);
    return true;
}

namespace {

// Where the run of `uris` starts in `items`, nearest to `near`; -1 if absent.
int findRun(const std::vector<PlaylistItem>& items, const std::vector<std::string>& uris, int near) {
    if (uris.empty()) return -1;
    const int size = static_cast<int>(items.size());
    const int n = static_cast<int>(uris.size());
    int best = -1;
    for (int i = 0; i + n <= size; ++i) {
        bool match = true;
        for (int k = 0; k < n && match; ++k) match = items[i + k].uri == uris[k];
        if (match && (best < 0 || std::abs(i - near) < std::abs(best - near))) best = i;
    }
    return best;
}

// Where `uri` is in `items`, nearest to `near`; -1 if absent.
int findItem(const std::vector<PlaylistItem>& items, const std::string& uri, int near) {
    return findRun(items, {uri}, near);
}

std::vector<std::string> urisOf(const std::vector<PlaylistItem>& items, int from, int count) {
    std::vector<std::string> out;
    for (int i = from; i < from + count && i < static_cast<int>(items.size()); ++i)
        out.push_back(items[i].uri);
    return out;
}

// Where an insertion made after `before` (an item of the playlist it was made
// on, or none for the top) lands in `items`; `fallback` when it is gone.
int anchorPosition(const std::vector<PlaylistItem>& items, const PlaylistItem* before, int fallback) {
    const int size = static_cast<int>(items.size());
    if (!before) return 0;
    const int found = findItem(items, before->uri, fallback - 1);
    return found >= 0 ? found + 1 : std::clamp(fallback, 0, size);
}

// Takes the items a removal or move meant out of `items`, wherever they went.
// Returns them in order, and where the first one was.
std::vector<PlaylistItem> takeMeant(std::vector<PlaylistItem>& items, const std::vector<std::string>& meant,
                                    int near, int& at) {
    std::vector<PlaylistItem> taken;
    const int run = findRun(items, meant, near);
    if (run >= 0) {
        at = run;
        taken.assign(items.begin() + run, items.begin() + run + static_cast<int>(meant.size()));
        items.erase(items.begin() + run, items.begin() + run + static_cast<int>(meant.size()));
        return taken;
    }
    // Not together any more: each one where it is now.
    at = -1;
    for (const auto& uri : meant) {
        const int found = findItem(items, uri, near);
        if (found < 0) continue;
        if (at < 0 || found < at) at = found;
        taken.push_back(items[found]);
        items.erase(items.begin() + found);
    }
    return taken;
}

} // namespace

namespace {

// The URIs a removal or move meant: those it names, else those at its rows
// of the playlist it was made on.
std::vector<std::string> meantUris(const PlaylistChange& change, const Playlist& madeOn) {
    if (change.items.empty()) return urisOf(madeOn.items, change.position, change.count);
    std::vector<std::string> out;
    for (const auto& item : change.items) out.push_back(item.uri);
    return out;
}

} // namespace

bool replayChange(Playlist& playlist, const PlaylistChange& change, const Playlist& madeOn) {
    auto& items = playlist.items;
    switch (change.kind) {
    case Kind::Rename:
    case Kind::Describe:
        return applyChange(playlist, change);
    case Kind::Insert: {
        const PlaylistItem* before = nullptr;
        if (change.position > 0 && change.position <= static_cast<int>(madeOn.items.size()))
            before = &madeOn.items[change.position - 1];
        const int at = anchorPosition(items, before, change.position);
        // Both copies inserted the same thing at the same place: keep one.
        const int n = static_cast<int>(change.items.size());
        if (at + n <= static_cast<int>(items.size()) &&
            std::equal(change.items.begin(), change.items.end(), items.begin() + at))
            return true;
        items.insert(items.begin() + at, change.items.begin(), change.items.end());
        return true;
    }
    case Kind::Remove: {
        int at = 0;
        return !takeMeant(items, meantUris(change, madeOn), change.position, at).empty();
    }
    case Kind::Move: {
        int at = 0;
        const auto block = takeMeant(items, meantUris(change, madeOn), change.position, at);
        if (block.empty()) return false;
        // The item the block was put after, in the list as it was without the block.
        std::vector<PlaylistItem> rest = madeOn.items;
        if (change.position + change.count <= static_cast<int>(rest.size()))
            rest.erase(rest.begin() + change.position, rest.begin() + change.position + change.count);
        const PlaylistItem* before = nullptr;
        if (change.destination > 0 && change.destination <= static_cast<int>(rest.size()))
            before = &rest[change.destination - 1];
        const int to = anchorPosition(items, before, change.destination);
        items.insert(items.begin() + to, block.begin(), block.end());
        return true;
    }
    }
    return false;
}

// ── Diffing and merging ─────────────────────────────────────────────────────

std::vector<PlaylistChange> diff(const Playlist& from, const Playlist& to) {
    std::vector<PlaylistChange> changes;
    if (from.name != to.name) changes.push_back(PlaylistChange::rename(to.name));
    if (from.description != to.description) changes.push_back(PlaylistChange::describe(to.description));

    const auto& a = from.items;
    const auto& b = to.items;
    // What the two share at either end is left alone.
    size_t prefix = 0;
    while (prefix < a.size() && prefix < b.size() && a[prefix] == b[prefix]) ++prefix;
    size_t suffix = 0;
    while (suffix < a.size() - prefix && suffix < b.size() - prefix &&
           a[a.size() - 1 - suffix] == b[b.size() - 1 - suffix])
        ++suffix;
    const int n = static_cast<int>(a.size() - prefix - suffix);
    const int m = static_cast<int>(b.size() - prefix - suffix);
    if (n == 0 && m == 0) return changes;

    // lcs[i][j]: the longest common subsequence of a[i..] and b[j..] (of the
    // middle parts). Too big a table: replace the middle whole.
    const bool small = static_cast<long long>(n + 1) * (m + 1) <= 4'000'000LL;
    std::vector<int> lcs;
    if (small) {
        lcs.assign(static_cast<size_t>(n + 1) * (m + 1), 0);
        const auto at = [m](int i, int j) { return static_cast<size_t>(i) * (m + 1) + j; };
        for (int i = n - 1; i >= 0; --i)
            for (int j = m - 1; j >= 0; --j)
                lcs[at(i, j)] = a[prefix + i] == b[prefix + j]
                                    ? lcs[at(i + 1, j + 1)] + 1
                                    : std::max(lcs[at(i + 1, j)], lcs[at(i, j + 1)]);
    }
    const auto lcsAt = [&](int i, int j) { return lcs[static_cast<size_t>(i) * (m + 1) + j]; };

    int i = 0, j = 0;
    int position = static_cast<int>(prefix);
    PlaylistChange* run = nullptr; // the removal or insertion being extended
    while (i < n || j < m) {
        const bool same = small && i < n && j < m && a[prefix + i] == b[prefix + j];
        if (same) {
            ++i, ++j, ++position;
            run = nullptr;
        } else if (j < m && (i == n || (small && lcsAt(i, j + 1) >= lcsAt(i + 1, j)))) {
            if (!run || run->kind != Kind::Insert) {
                changes.push_back(PlaylistChange::insert(position, {}));
                run = &changes.back();
            }
            run->items.push_back(b[prefix + j]);
            ++j, ++position;
        } else {
            if (!run || run->kind != Kind::Remove) {
                changes.push_back(PlaylistChange::remove(position, 0));
                run = &changes.back();
            }
            ++run->count;
            run->items.push_back(a[prefix + i]);
            ++i;
        }
    }
    return changes;
}

Playlist merge(const Playlist& base, const Playlist& ours, const Playlist& theirs) {
    Playlist result = theirs;
    Playlist state = base;
    for (const auto& change : diff(base, ours)) {
        replayChange(result, change, state);
        applyChange(state, change);
    }
    return result;
}

std::vector<PlaylistChange> removeRows(std::vector<int> rows, int size) {
    rows.erase(std::remove_if(rows.begin(), rows.end(), [size](int r) { return r < 0 || r >= size; }), rows.end());
    std::sort(rows.begin(), rows.end(), std::greater<int>());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    std::vector<PlaylistChange> changes;
    for (size_t k = 0; k < rows.size();) {
        size_t end = k + 1;
        while (end < rows.size() && rows[end] == rows[end - 1] - 1) ++end;
        changes.push_back(PlaylistChange::remove(rows[end - 1], static_cast<int>(end - k)));
        k = end;
    }
    return changes;
}

std::vector<PlaylistChange> moveRows(std::vector<int> rows, int position, int size, std::vector<int>* newRows) {
    rows.erase(std::remove_if(rows.begin(), rows.end(), [size](int r) { return r < 0 || r >= size; }), rows.end());
    std::sort(rows.begin(), rows.end());
    rows.erase(std::unique(rows.begin(), rows.end()), rows.end());
    std::vector<PlaylistChange> changes;
    if (rows.empty()) return changes;
    position = std::clamp(position, 0, size);

    std::vector<int> rest;
    int insertAt = 0;
    for (int r = 0; r < size; ++r) {
        if (std::binary_search(rows.begin(), rows.end(), r)) continue;
        if (r < position) ++insertAt;
        rest.push_back(r);
    }
    // Move one row at a time on a copy of the order, each just after the
    // one before it (the first after the row it is to follow).
    std::vector<int> order(size);
    for (int r = 0; r < size; ++r) order[r] = r;
    const auto indexOf = [&order](int row) {
        return static_cast<int>(std::find(order.begin(), order.end(), row) - order.begin());
    };
    for (size_t k = 0; k < rows.size(); ++k) {
        const int from = indexOf(rows[k]);
        order.erase(order.begin() + from);
        int to = 0;
        if (k > 0) to = indexOf(rows[k - 1]) + 1;
        else if (insertAt > 0) to = indexOf(rest[insertAt - 1]) + 1;
        order.insert(order.begin() + to, rows[k]);
        if (from != to) changes.push_back(PlaylistChange::move(from, 1, to));
        if (newRows) newRows->push_back(insertAt + static_cast<int>(k));
    }
    return changes;
}

std::string describe(const std::vector<PlaylistChange>& changes) {
    if (changes.empty()) return "No changes";
    const auto items = [](int n) { return std::to_string(n) + (n == 1 ? " item" : " items"); };
    int added = 0, removed = 0, moved = 0;
    std::string renamed;
    bool described = false;
    for (const auto& c : changes) {
        switch (c.kind) {
        case Kind::Rename:   renamed = c.text; break;
        case Kind::Describe: described = true; break;
        case Kind::Insert:   added += static_cast<int>(c.items.size()); break;
        case Kind::Remove:   removed += c.count; break;
        case Kind::Move:     moved += c.count; break;
        }
    }
    std::vector<std::string> parts;
    if (!renamed.empty()) parts.push_back("Rename to \"" + renamed + "\"");
    if (described) parts.push_back("Change the description");
    if (added) parts.push_back("Add " + items(added));
    if (removed) parts.push_back("Remove " + items(removed));
    if (moved) parts.push_back("Move " + items(moved));
    std::string text;
    for (size_t k = 0; k < parts.size(); ++k) {
        if (k) text += ", ";
        // Only the first part starts with a capital.
        std::string part = parts[k];
        if (k && !part.empty()) part[0] = static_cast<char>(std::tolower(static_cast<unsigned char>(part[0])));
        text += part;
    }
    return text;
}

// ── JSON ────────────────────────────────────────────────────────────────────

namespace {

const char* opName(Kind kind) {
    switch (kind) {
    case Kind::Rename:   return "rename";
    case Kind::Describe: return "describe";
    case Kind::Insert:   return "insert";
    case Kind::Remove:   return "remove";
    case Kind::Move:     return "move";
    }
    return "";
}

std::string textField(const nlohmann::json& json, const char* key) {
    if (!json.contains(key) || json.at(key).is_null()) return {};
    if (!json.at(key).is_string()) throw std::invalid_argument(std::string("\"") + key + "\" is not a string");
    return json.at(key).get<std::string>();
}

int64_t numberField(const nlohmann::json& json, const char* key) {
    if (!json.contains(key) || json.at(key).is_null()) return 0;
    if (!json.at(key).is_number()) throw std::invalid_argument(std::string("\"") + key + "\" is not a number");
    return json.at(key).get<int64_t>();
}

int intField(const nlohmann::json& json, const char* key) {
    const int64_t value = numberField(json, key);
    if (value < std::numeric_limits<int>::min() || value > std::numeric_limits<int>::max())
        throw std::invalid_argument(std::string("\"") + key + "\" is out of range");
    return static_cast<int>(value);
}

const nlohmann::json& arrayField(const nlohmann::json& json, const char* key) {
    static const nlohmann::json empty = nlohmann::json::array();
    if (!json.contains(key) || json.at(key).is_null()) return empty;
    if (!json.at(key).is_array()) throw std::invalid_argument(std::string("\"") + key + "\" is not an array");
    return json.at(key);
}

void requireObject(const nlohmann::json& json, const char* what) {
    if (!json.is_object()) throw std::invalid_argument(std::string(what) + " is not an object");
}

} // namespace

nlohmann::json toJson(const PlaylistItem& item) {
    nlohmann::json json = {{"uri", item.uri}};
    if (!item.title.empty()) json["title"] = item.title;
    if (!item.creator.empty()) json["creator"] = item.creator;
    if (item.durationMs) json["durationMs"] = item.durationMs;
    return json;
}

nlohmann::json toJson(const Playlist& playlist) {
    nlohmann::json items = nlohmann::json::array();
    for (const auto& item : playlist.items) items.push_back(toJson(item));
    return {{"uri", playlist.uri},         {"name", playlist.name},         {"description", playlist.description},
            {"owner", playlist.owner},     {"revision", playlist.revision}, {"items", std::move(items)}};
}

nlohmann::json toJson(const PlaylistChange& change) {
    nlohmann::json json = {{"op", opName(change.kind)}};
    switch (change.kind) {
    case Kind::Rename: json["name"] = change.text; break;
    case Kind::Describe: json["description"] = change.text; break;
    case Kind::Insert: {
        nlohmann::json items = nlohmann::json::array();
        for (const auto& item : change.items) items.push_back(toJson(item));
        json["position"] = change.position;
        json["items"] = std::move(items);
        break;
    }
    case Kind::Remove:
        json["position"] = change.position;
        json["count"] = change.count;
        break;
    case Kind::Move:
        json["position"] = change.position;
        json["count"] = change.count;
        json["destination"] = change.destination;
        break;
    }
    if ((change.kind == Kind::Remove || change.kind == Kind::Move) && !change.items.empty()) {
        nlohmann::json items = nlohmann::json::array();
        for (const auto& item : change.items) items.push_back(toJson(item));
        json["items"] = std::move(items);
    }
    return json;
}

nlohmann::json toJson(const PlaylistRevision& revision) {
    return {{"id", revision.id},         {"parents", revision.parents},       {"author", revision.author},
            {"timestamp", revision.timestamp}, {"message", revision.message}, {"changes", toJson(revision.changes)}};
}

nlohmann::json toJson(const std::vector<PlaylistChange>& changes) {
    nlohmann::json json = nlohmann::json::array();
    for (const auto& change : changes) json.push_back(toJson(change));
    return json;
}

nlohmann::json toJson(const std::vector<PlaylistRevision>& revisions) {
    nlohmann::json json = nlohmann::json::array();
    for (const auto& revision : revisions) json.push_back(toJson(revision));
    return json;
}

PlaylistItem itemFromJson(const nlohmann::json& json) {
    if (json.is_string()) return PlaylistItem(json.get<std::string>()); // just its URI
    requireObject(json, "an item");
    PlaylistItem item(textField(json, "uri"));
    if (item.uri.empty()) throw std::invalid_argument("an item has no \"uri\"");
    item.title = textField(json, "title");
    item.creator = textField(json, "creator");
    item.durationMs = numberField(json, "durationMs");
    return item;
}

Playlist playlistFromJson(const nlohmann::json& json) {
    requireObject(json, "a playlist");
    Playlist playlist;
    playlist.uri = textField(json, "uri");
    playlist.name = textField(json, "name");
    playlist.description = textField(json, "description");
    playlist.owner = textField(json, "owner");
    playlist.revision = textField(json, "revision");
    for (const auto& item : arrayField(json, "items")) playlist.items.push_back(itemFromJson(item));
    return playlist;
}

PlaylistChange changeFromJson(const nlohmann::json& json) {
    requireObject(json, "a change");
    const std::string op = textField(json, "op");
    if (op == "rename") return PlaylistChange::rename(textField(json, "name"));
    if (op == "describe") return PlaylistChange::describe(textField(json, "description"));
    if (op == "insert") {
        std::vector<PlaylistItem> items;
        for (const auto& item : arrayField(json, "items")) items.push_back(itemFromJson(item));
        return PlaylistChange::insert(intField(json, "position"), std::move(items));
    }
    if (op == "remove" || op == "move") {
        const int count = json.contains("count") ? intField(json, "count") : 1;
        PlaylistChange change = op == "remove"
                                    ? PlaylistChange::remove(intField(json, "position"), count)
                                    : PlaylistChange::move(intField(json, "position"), count, intField(json, "destination"));
        if (json.contains("items"))
            for (const auto& item : arrayField(json, "items")) change.items.push_back(itemFromJson(item));
        return change;
    }
    throw std::invalid_argument("unknown change \"" + op + "\"");
}

PlaylistRevision revisionFromJson(const nlohmann::json& json) {
    requireObject(json, "a revision");
    PlaylistRevision revision;
    revision.id = textField(json, "id");
    for (const auto& parent : arrayField(json, "parents")) {
        if (!parent.is_string()) throw std::invalid_argument("a parent is not a string");
        revision.parents.push_back(parent.get<std::string>());
    }
    revision.author = textField(json, "author");
    revision.timestamp = numberField(json, "timestamp");
    revision.message = textField(json, "message");
    revision.changes = changesFromJson(arrayField(json, "changes"));
    return revision;
}

std::vector<PlaylistChange> changesFromJson(const nlohmann::json& json) {
    if (!json.is_array()) throw std::invalid_argument("changes are not an array");
    std::vector<PlaylistChange> changes;
    for (const auto& change : json) changes.push_back(changeFromJson(change));
    return changes;
}

std::vector<PlaylistRevision> revisionsFromJson(const nlohmann::json& json) {
    if (!json.is_array()) throw std::invalid_argument("revisions are not an array");
    std::vector<PlaylistRevision> revisions;
    for (const auto& revision : json) revisions.push_back(revisionFromJson(revision));
    return revisions;
}

} // namespace playlist
} // namespace space

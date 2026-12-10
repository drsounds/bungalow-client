#include "playlist/PlaylistPolicy.h"

#include "SPContentPolicy.h"

#include <algorithm>
#include <stdexcept>

namespace space {
namespace playlist {
namespace policy {

namespace content = ::space::policy;

namespace {

void require(const content::Verdict& verdict) {
    if (!verdict) throw std::runtime_error(verdict.reason);
}

} // namespace

std::string checkItem(const PlaylistItem& item) {
    if (auto verdict = content::checkShareableUri(item.uri); !verdict) return verdict.reason;
    if (auto verdict = content::checkMetadata(item.title, kMaxTextLength, "A title"); !verdict) return verdict.reason;
    if (auto verdict = content::checkMetadata(item.creator, kMaxTextLength, "An artist name"); !verdict)
        return verdict.reason;
    if (item.durationMs < 0) return "A duration can't be negative.";
    return {};
}

void checkChanges(const std::vector<PlaylistChange>& changes, const std::string& message) {
    require(content::checkMetadata(message, kMaxMessageLength, "The change's description"));
    size_t inserted = 0;
    for (const auto& change : changes) {
        switch (change.kind) {
        case PlaylistChange::Kind::Rename:
            checkName(change.text);
            break;
        case PlaylistChange::Kind::Describe:
            require(content::checkMetadata(change.text, kMaxDescriptionLength, "The description"));
            break;
        case PlaylistChange::Kind::Insert:
            inserted += change.items.size();
            if (inserted > kMaxItems)
                throw std::runtime_error("A playlist holds at most " + std::to_string(kMaxItems) + " entries.");
            for (const auto& item : change.items) {
                const std::string reason = checkItem(item);
                if (!reason.empty()) throw std::runtime_error(reason);
            }
            break;
        case PlaylistChange::Kind::Remove:
        case PlaylistChange::Kind::Move:
            // These name existing entries, which are matched, not added.
            break;
        }
    }
}

void checkName(const std::string& name) {
    require(content::checkMetadata(name, kMaxNameLength, "The name"));
}

void checkSize(const Playlist& playlist) {
    if (playlist.items.size() > kMaxItems)
        throw std::runtime_error("A playlist holds at most " + std::to_string(kMaxItems) + " entries.");
}

std::string shareableText(const std::string& text, size_t maxLength) {
    return content::checkMetadata(text, maxLength, "text") ? text : std::string();
}

size_t sanitize(Playlist& playlist) {
    playlist.name = shareableText(playlist.name, kMaxNameLength);
    playlist.description = shareableText(playlist.description, kMaxDescriptionLength);
    playlist.owner = shareableText(playlist.owner, kMaxTextLength);
    const size_t before = playlist.items.size();
    auto& items = playlist.items;
    items.erase(std::remove_if(items.begin(), items.end(),
                               [](const PlaylistItem& item) { return !content::checkShareableUri(item.uri); }),
                items.end());
    if (items.size() > kMaxItems) items.resize(kMaxItems);
    for (auto& item : items) {
        item.title = shareableText(item.title, kMaxTextLength);
        item.creator = shareableText(item.creator, kMaxTextLength);
        if (item.durationMs < 0) item.durationMs = 0;
    }
    return before - items.size();
}

std::vector<std::string> shareableRefs(const std::vector<std::string>& refs) {
    std::vector<std::string> kept;
    for (const auto& ref : refs)
        if (kept.size() < kMaxItems && content::checkShareableUri(ref)) kept.push_back(ref);
    return kept;
}

} // namespace policy
} // namespace playlist
} // namespace space

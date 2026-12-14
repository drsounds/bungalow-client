#include "app/catalogue/EntityStore.h"
#include "app/playlist/PlaylistView.h"
#include "search/SearchGrouping.h"

#include "app/library/MusicEditActions.h"
#include "app/library/MusicEntityRepository.h"
#include "app/youtube/YouTubeSearch.h"
#include "app/playlist/PlaylistEntries.h"
#include "app/playlist/PlaylistItemRow.h"
#include "app/playlist/PlaylistServices.h"
#include "playlist/RootlistEvents.h"
#include "playlist/RootlistManager.h"
#include "playlist/Upsl.h"
#include "service/PlaylistService.h"

#include "Database.h"
#include "BungalowApp.h"
#include "PlatformUi.h"
#include "SPTabBarElement.h"
#include "SPTableElement.h"

#include <algorithm>
#include <ctime>
#include <limits>
#include <map>

namespace space {
namespace app {
namespace {

// The ISRC of an ISRC content ref, including the legacy bungalow: forms
// (RFC-0001 §7), or "".
std::string isrcOf(const std::string& ref) {
    for (const char* prefix : { "musik:isrc:", "bungalow:recording:isrc:", "bungalow:isrc:" }) {
        const std::string p = prefix;
        if (ref.rfind(p, 0) == 0) return ref.substr(p.size());
    }
    return {};
}

// key -> percent-decoded value of a musik:artist:<a>:release:<r>[:track:<n>]
// :name:<n>[:version:<v>] ref (RFC-0002 §6); empty for any other ref.
std::map<std::string, std::string> nameRefFields(const std::string& ref) {
    std::map<std::string, std::string> fields;
    const std::string prefix = "musik:";
    if (ref.rfind(prefix + "artist:", 0) != 0) return fields;
    std::vector<std::string> parts;
    size_t start = prefix.size();
    while (start <= ref.size()) {
        const size_t colon = std::min(ref.find(':', start), ref.size());
        parts.push_back(ref.substr(start, colon - start));
        start = colon + 1;
    }
    for (size_t i = 0; i + 1 < parts.size(); i += 2)
        fields[parts[i]] = playlist::percentDecode(parts[i + 1]);
    return fields;
}

// key -> decoded value of a musik:track?name=…[&artist_name=…] ref (RFC-0002 §7);
// empty for any other ref, or one without a name.
std::map<std::string, std::string> queryRefFields(const std::string& ref) {
    std::map<std::string, std::string> fields;
    const std::string prefix = "musik:track?";
    if (ref.rfind(prefix, 0) != 0) return fields;
    size_t start = prefix.size();
    while (start < ref.size()) {
        const size_t amp = std::min(ref.find('&', start), ref.size());
        const std::string pair = ref.substr(start, amp - start);
        const size_t eq = pair.find('=');
        if (eq != std::string::npos) {
            std::string value = pair.substr(eq + 1);
            std::replace(value.begin(), value.end(), '+', ' ');  // form encoding (§4.1)
            fields[pair.substr(0, eq)] = playlist::percentDecode(value);
        }
        start = amp + 1;
    }
    if (fields.count("name") == 0 || fields.at("name").empty()) fields.clear();
    return fields;
}

// The entity a playlist's stored URI refers to. What the library has becomes
// that entity; anything else is listed by the name its URI carries.
std::shared_ptr<const Entity> entityFor(const MusicEntityRepository& library, const std::string& ref) {
    const std::string isrc = isrcOf(ref);
    if (!isrc.empty()) {
        const auto tracks = library.tracksForRecording(isrc);
        if (!tracks.empty()) return tracks.front();
        const auto known = catalogue::EntityStore::instance().recording("musik:isrc:" + isrc);
        if (!known.empty())
            return std::make_shared<UnresolvedEntity>(ref, known.front().title, known.front().artist, isrc);
        return std::make_shared<UnresolvedEntity>(ref, isrc, "", isrc);
    }
    if (ref.rfind("musik:upc:", 0) == 0) {
        if (auto release = library.release(ref.substr(std::string("musik:upc:").size())))
            return release;
        const auto known = catalogue::EntityStore::instance().release(ref);
        if (!known.empty())
            return std::make_shared<UnresolvedEntity>(ref, known.front().title, known.front().artist);
    } else if (ref.rfind("musik:isni:", 0) == 0) {
        if (auto artist = library.artist(ref.substr(std::string("musik:isni:").size())))
            return artist;
    } else if (ref.rfind("musik:label:", 0) == 0) {
        const std::string id = ref.substr(std::string("musik:label:").size());
        if (!id.empty() && std::all_of(id.begin(), id.end(), [](unsigned char c) { return std::isdigit(c); }))
            if (auto label = library.label(std::stoll(id)))
                return label;
    } else if (const auto query = queryRefFields(ref); !query.empty()) {
        // musik:track?name=…&artist_name=…: a recording by whatever is known of it.
        const auto field = [&query](const char* key) {
            const auto found = query.find(key);
            return found == query.end() ? std::string() : found->second;
        };
        std::string name = field("name");
        if (!field("version").empty()) name += " (" + field("version") + ")";
        return std::make_shared<UnresolvedEntity>(ref, std::move(name), field("artist_name"), "", true);
    } else if (const auto fields = nameRefFields(ref); !fields.empty() && fields.count("name") == 0) {
        // musik:artist:<name>: an artist known only by name; the library's, when it has them.
        const std::string artist = fields.count("artist") ? fields.at("artist") : std::string();
        const std::string wanted = search::normalizeName(artist);
        for (const auto& candidate : library.artists())
            if (search::normalizeName(candidate->name()) == wanted) return candidate;
        return std::make_shared<UnresolvedEntity>(ref, artist);
    } else if (const auto fields = nameRefFields(ref); !fields.empty()) {
        const auto field = [&fields](const char* key) {
            const auto found = fields.find(key);
            return found == fields.end() ? std::string() : found->second;
        };
        std::string name = field("name");
        if (!field("version").empty()) name += " (" + field("version") + ")";
        return std::make_shared<UnresolvedEntity>(ref, std::move(name), field("artist"), "", true);
    }
    // A link to a service's own page, such as a YouTube video, is what that service plays.
    if (const std::string id = youtube::videoIdFromUrl(ref); !id.empty())
        return std::make_shared<UnresolvedEntity>(ref, "YouTube video " + id, "", "", false, ref);
    return std::make_shared<UnresolvedEntity>(ref, ref);
}

using service::PlaylistService;

void showError(const std::string& message) {
    if (auto* app = BungalowApp::current()) app->showError(message);
}

} // namespace

PlaylistView::PlaylistView(SPElement* parent, Database* db) : MusicBrowseView(parent, db) {
    addPage("tracks", "Playlist", "", {MusicColumn::Number, MusicColumn::Name, MusicColumn::Artists});
    this->tabBar->addToolButton("add", "+");
    this->tabBar->addToolButton("actions", "\xe2\x80\xa6");  // …
}

PlaylistView::~PlaylistView() {
    *m_alive = false;
}

PlaylistService* PlaylistView::service() const {
    return playlists::serviceFor(m_uri);
}

void PlaylistView::onToolButton(const std::string& id) {
    if (id == "actions") {
        showActions();
        return;
    }
    if (id != "add" || !m_db)
        return;
    if (!acceptsDrop()) {
        showError("Entries can only be added to your own playlists.");
        return;
    }
    const std::string ref = views::edit::playlistEntry(*m_db);
    if (ref.empty())
        return;
    if (onDropRefs({ref}, std::numeric_limits<int>::max()))
        refresh();
}

bool PlaylistView::acceptsUri(const std::string& uri) {
    return playlists::serviceFor(uri) != nullptr;
}

void PlaylistView::navigate(const std::string& uri) {
    // Undo takes back this playlist's deletions; another one starts afresh.
    if (uri != m_uri)
        for (auto& page : m_pages)
            page->table->clearUndoHistory();
    m_uri = uri;
    setTabBaseUri(uri);
    // Opening a versioned playlist pulls its changes; what is here shows meanwhile.
    auto* current = service();
    m_fetching = false;
    if (current && current->isVersioned()) {
        try {
            m_fetching = !current->getPlaylist(uri);
        } catch (const std::exception&) {
        }
    }
    MusicBrowseView::navigate(uri);
    fetch(true);
}

void PlaylistView::fetch(bool reportErrors) {
    auto* current = service();
    if (!current || !current->isVersioned()) return;
    std::weak_ptr<bool> alive = m_alive;
    const std::string uri = m_uri;
    playlists::syncLater(uri, [this, alive, uri, reportErrors](bool changed, const std::string& error) {
        const auto living = alive.lock();
        if (!living || !*living || uri != m_uri) return;
        const bool wasFetching = m_fetching;
        m_fetching = false;
        // A change fired RootlistEvents, which refreshes; a first fetch that
        // found nothing still has to say so.
        if (!changed && wasFetching) refresh();
        if (!error.empty() && reportErrors) showError("The playlist's latest changes could not be fetched: " + error);
    });
}

void PlaylistView::send() {
    std::weak_ptr<bool> alive = m_alive;
    playlists::syncLater(m_uri, [alive](bool, const std::string& error) {
        const auto living = alive.lock();
        if (living && *living && !error.empty())
            showError("Your change is kept here until it can be sent: " + error);
    });
}

void PlaylistView::reload() {
    std::string heading = "Playlist not found";
    std::vector<std::shared_ptr<const MusicEntity>> items;
    auto* current = service();
    std::optional<PlaylistService::Playlist> found;
    if (current) {
        try {
            found = current->getPlaylist(m_uri);
        } catch (const std::exception& e) {
            showError(std::string("Could not load this playlist: ") + e.what());
        }
    }
    if (found) {
        heading = found->name.empty() ? "Untitled playlist" : found->name;
        if (!current->can(m_uri, PlaylistService::Write))
            heading += found->owner.empty() ? " (read-only)" : " \xe2\x80\x94 shared by " + found->owner;  // —
        const MusicEntityRepository library(*m_db);
        for (size_t i = 0; i < found->items.size(); ++i)
            items.push_back(std::make_shared<PlaylistItemRow>(
                static_cast<int>(i), entityFor(library, found->items[i].uri)));
    } else if (m_fetching) {
        heading = "Fetching the playlist\xe2\x80\xa6";
    }
    this->tabBar->getTabs().front()->name = heading;
    m_pages.front()->source->setEntities(items);
    this->tabBar->invalidate();
}

void PlaylistView::onActivate(Page& page, int row) {
    playFrom(page, row);
}

void PlaylistView::onContextMenu(Page& page, int row) {
    const auto entity = page.source->rowAt(row);
    if (!entity)
        return;
    enum { ID_PLAY = 10400, ID_PLAY_WITH, ID_CUT, ID_COPY, ID_PASTE, ID_DELETE };
    platform::MenuItems items = {{ID_PLAY, "Play"}};
    // Whatever the library lacks can still be found on the installed services.
    if (entity->isResolvable())
        items.push_back({ID_PLAY_WITH, "Play with..."});
    // The entries go to and from the clipboard as URIs, as they do in a drag.
    SPTableElement* const table = page.table;
    const bool editable = acceptsDrop();
    if (editable)
        items.push_back({ID_CUT, "Cut"});
    items.push_back({ID_COPY, "Copy"});
    if (editable && table->canPaste())
        items.push_back({ID_PASTE, "Paste"});
    if (editable)
        items.push_back({ID_DELETE, "Delete"});
    switch (platform::showPopupMenu(items)) {
    case ID_PLAY:
        playFrom(page, row);
        break;
    case ID_PLAY_WITH:
        playFrom(page, row, true);
        break;
    case ID_CUT:
        table->cutSelectedRows();
        break;
    case ID_COPY:
        table->copySelectedRows();
        break;
    case ID_PASTE:
        table->pasteFromClipboard();
        break;
    case ID_DELETE:
        table->deleteSelectedRows();
        break;
    default:
        break;
    }
}

bool PlaylistView::acceptsDrop() const {
    auto* current = service();
    return m_db && current && current->can(m_uri, PlaylistService::Write) && !m_fetching;
}

bool PlaylistView::onDropRefs(const std::vector<std::string>& refs, int position) {
    auto* current = service();
    try {
        if (!current || !acceptsDrop()) throw std::runtime_error("This playlist isn't yours to change.");
        // Local files become musik: links to what they hold (PlaylistEntries.h).
        current->insertItems(m_uri, position, playlists::entriesForRefs(refs, m_db));
    } catch (const std::exception& e) {
        showError(std::string("Could not add items to this playlist: ") + e.what());
        return false;
    }
    playlist::RootlistEvents::fireChanged();
    send();
    return true;
}

std::function<void()> PlaylistView::onDeleteRows(Page& /*page*/, const std::vector<int>& rows) {
    auto* current = service();
    if (!current) return {};
    if (!acceptsDrop()) {
        showError("Entries can only be removed from your own playlists.");
        return {};
    }
    std::optional<PlaylistService::Playlist> before;
    try {
        before = current->getPlaylist(m_uri);
        if (!before) return {};
        const auto changes = playlist::removeRows(rows, static_cast<int>(before->items.size()));
        if (changes.empty()) return {};
        current->applyChanges(m_uri, changes, {});
    } catch (const std::exception& e) {
        showError(std::string("Could not remove the entries from this playlist: ") + e.what());
        return {};
    }
    refresh();
    send();
    // Undone by a change of its own, which puts the entries back.
    const std::string uri = m_uri;
    const auto items = before->items;
    std::weak_ptr<bool> alive = m_alive;
    return [this, alive, uri, items] {
        const auto living = alive.lock();
        auto* service = playlists::serviceFor(uri);
        if (!living || !*living || !service) return;
        try {
            const auto now = service->getPlaylist(uri);
            if (!now) return;
            PlaylistService::Playlist restored = *now;
            restored.items = items;
            service->applyChanges(uri, playlist::diff(*now, restored), "Put back removed items");
        } catch (const std::exception& e) {
            showError(std::string("The entries could not be put back: ") + e.what());
            return;
        }
        if (uri == m_uri) refresh();
        playlists::syncLater(uri);
    };
}

bool PlaylistView::onMoveRows(const std::vector<int>& rows, int position, std::vector<int>& newRows) {
    auto* current = service();
    if (!current || !acceptsDrop()) return false;
    try {
        current->moveRows(m_uri, rows, position, &newRows);
    } catch (const std::exception& e) {
        showError(std::string("Could not reorder this playlist: ") + e.what());
        return false;
    }
    send();
    return !newRows.empty();
}

// ── The "…" menu ────────────────────────────────────────────────────────────

void PlaylistView::showActions() {
    auto* current = service();
    if (!current || !m_db) return;
    enum { ID_SUBSCRIBE = 10500, ID_UNSUBSCRIBE, ID_FORK, ID_PROPOSE, ID_FETCH, ID_HISTORY };
    const bool listed = playlist::RootlistManager::contains(*m_db, m_uri);
    const auto features = current->getFeatures();
    platform::MenuItems items;
    if (!listed) items.push_back({ID_SUBSCRIBE, "Add to your playlists"});
    if (current->can(m_uri, PlaylistService::Fork) && (features & PlaylistService::Forks))
        items.push_back({ID_FORK, "Fork (make a copy of your own)"});
    if ((features & PlaylistService::MergeRequests) && current->can(m_uri, PlaylistService::Write))
        items.push_back({ID_PROPOSE, "Propose changes to the original..."});
    if (current->isVersioned()) {
        items.push_back({ID_FETCH, "Fetch changes"});
        items.push_back({ID_HISTORY, "History..."});
    }
    if (listed) items.push_back({ID_UNSUBSCRIBE, "Remove from your playlists"});
    if (items.empty()) return;
    switch (platform::showPopupMenu(items)) {
    case ID_SUBSCRIBE: {
        std::string name = "Playlist";
        try {
            if (auto found = current->getPlaylist(m_uri); found && !found->name.empty()) name = found->name;
        } catch (const std::exception&) {
        }
        playlist::RootlistManager::add(*m_db, m_uri, name, 0);
        break;
    }
    case ID_UNSUBSCRIBE:
        playlist::RootlistManager::remove(*m_db, m_uri);
        break;
    case ID_FORK:
        fork();
        break;
    case ID_PROPOSE:
        proposeChanges();
        break;
    case ID_FETCH:
        fetch(true);
        break;
    case ID_HISTORY:
        showHistory();
        break;
    default:
        break;
    }
}

void PlaylistView::fork() {
    auto* current = service();
    if (!current) return;
    std::string name = "Playlist";
    try {
        if (auto found = current->getPlaylist(m_uri); found && !found->name.empty()) name = found->name;
    } catch (const std::exception&) {
    }
    const std::string uri = m_uri;
    auto forkUri = std::make_shared<std::string>();
    playlists::inBackground([current, uri, forkUri] { *forkUri = current->forkPlaylist(uri); },
                            [this, name, forkUri, alive = std::weak_ptr<bool>(m_alive)](const std::string& error) {
        if (!error.empty()) {
            showError("The playlist could not be forked: " + error);
            return;
        }
        const auto living = alive.lock();
        if (!living || !*living || !m_db || forkUri->empty()) return;
        playlist::RootlistManager::add(*m_db, *forkUri, name, 0);
        if (auto* app = BungalowApp::current()) app->navigate(*forkUri);
    });
}

void PlaylistView::proposeChanges() {
    auto* current = service();
    if (!current) return;
    std::vector<platform::FormField> fields(2);
    fields[0].label = "Title";
    fields[0].required = true;
    fields[0].hint = "What the changes are, in a line";
    fields[1].label = "Description";
    fields[1].hint = "Why, for the playlist's owner (optional)";
    if (!platform::showFormDialog("Propose changes", fields)) return;
    const std::string uri = m_uri;
    const std::string title = fields[0].value;
    const std::string body = fields[1].value;
    auto url = std::make_shared<std::string>();
    playlists::inBackground([current, uri, title, body, url] { *url = current->requestMerge(uri, title, body); },
                            [url](const std::string& error) {
        if (!error.empty()) {
            showError("The changes could not be proposed: " + error);
            return;
        }
        if (url->rfind("http", 0) == 0) platform::openExternalUrl(*url);
    });
}

void PlaylistView::showHistory() {
    auto* current = service();
    if (!current) return;
    std::vector<PlaylistService::PlaylistRevision> revisions;
    try {
        revisions = current->getRevisions(m_uri, {}, 100);
    } catch (const std::exception& e) {
        showError(std::string("The history could not be read: ") + e.what());
        return;
    }
    if (revisions.empty()) {
        showError("This playlist has no history yet.");
        return;
    }
    std::vector<std::string> lines;
    for (const auto& revision : revisions) {
        char date[32] = "";
        const std::time_t when = static_cast<std::time_t>(revision.timestamp);
        if (const std::tm* tm = std::localtime(&when)) std::strftime(date, sizeof date, "%Y-%m-%d %H:%M", tm);
        std::string line = std::string(date) + "  " + revision.id.substr(0, 7) + "  " + revision.message;
        if (!revision.author.empty()) line += " (" + revision.author + ")";
        lines.push_back(std::move(line));
    }
    const bool writable = current->can(m_uri, PlaylistService::Write);
    const int chosen = platform::showChoiceDialog(
        "History", writable ? "Choose a revision to bring back as it was:" : "The playlist's revisions:", lines);
    if (!writable || chosen <= 0 || chosen >= static_cast<int>(revisions.size())) return;
    // Restoring is a revision of its own, so it can be undone the same way.
    const auto& revision = revisions[chosen];
    try {
        const auto now = current->getPlaylist(m_uri);
        const auto then = current->getSnapshot(m_uri, revision.id);
        if (!now || !then) throw std::runtime_error("that revision is gone");
        current->applyChanges(m_uri, playlist::diff(*now, *then), "Restore revision " + revision.id.substr(0, 7));
    } catch (const std::exception& e) {
        showError(std::string("The revision could not be restored: ") + e.what());
        return;
    }
    playlist::RootlistEvents::fireChanged();
    send();
}

} // namespace app
} // namespace space

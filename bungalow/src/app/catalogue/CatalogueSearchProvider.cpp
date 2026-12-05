#include "app/catalogue/CatalogueSearchProvider.h"

#include "app/catalogue/CatalogueUri.h"

#include <chrono>
#include <exception>
#include <map>

namespace space {
namespace app {
namespace {

using Clock = std::chrono::steady_clock;
using Results = std::vector<search::SearchResult>;

// Hits of each kind taken from one catalogue.
constexpr int kLimit = 6;
// Queries remembered before the cache starts over.
constexpr std::size_t kCacheSize = 32;
// How long a failed query is answered from the cache before it is retried.
constexpr std::chrono::seconds kRetryAfter{30};

std::string pageUri(const std::string& serviceId, catalogue::Kind kind, const std::string& query,
                    const std::string& artist = {}, const std::string& release = {}) {
    return catalogue::CatalogueUri{serviceId, kind, query, artist, release}.toString();
}

// Runs off the UI thread.
void collect(service::MusicCatalogueService& source, const std::string& query, Results& out) {
    const std::string id = source.getId();
    const std::string name = source.getName();
    int count = 0;
    for (const auto& artist : source.searchArtists(query)) {
        if (artist.id.empty()) continue;
        if (count++ >= kLimit) break;
        out.push_back({search::EntityKind::Artist, artist.name, name,
                       pageUri(id, catalogue::Kind::Releases, {}, artist.id), name});
    }
    count = 0;
    for (const auto& release : source.searchReleases(query)) {
        if (release.id.empty()) continue;
        if (count++ >= kLimit) break;
        out.push_back({search::EntityKind::Release, release.title, release.artist,
                       pageUri(id, catalogue::Kind::Recordings, {}, {}, release.id), name});
    }
}

} // namespace

struct CatalogueSearchProvider::State {
    struct Entry {
        bool pending = true;
        bool failed = false;
        Clock::time_point finished;
        Results results;
    };
    std::map<std::string, Entry> cache;
    std::function<void()> changed;
};

CatalogueSearchProvider::CatalogueSearchProvider(Catalogues catalogues, service::Executor background,
                                                 service::Executor ui, std::function<void()> changed)
    : m_catalogues(std::move(catalogues)),
      m_background(std::move(background)),
      m_ui(std::move(ui)),
      m_state(std::make_shared<State>()) {
    m_state->changed = std::move(changed);
}

CatalogueSearchProvider::~CatalogueSearchProvider() = default;

std::vector<search::SearchResult> CatalogueSearchProvider::search(const std::string& query) {
    const auto first = query.find_first_not_of(" \t");
    if (first == std::string::npos) return {};
    const std::string wanted = query.substr(first, query.find_last_not_of(" \t") - first + 1);

    const auto catalogues = m_catalogues();
    if (catalogues.empty()) return {};

    auto found = m_state->cache.find(wanted);
    const bool stale = found != m_state->cache.end() && !found->second.pending && found->second.failed &&
                       Clock::now() - found->second.finished >= kRetryAfter;
    if (found == m_state->cache.end() || stale) {
        if (m_state->cache.size() >= kCacheSize) m_state->cache.clear();
        State::Entry entry;
        for (auto* source : catalogues)
            entry.results.push_back({search::EntityKind::Other, "Searching " + source->getName() + "...", "",
                                     pageUri(source->getId(), catalogue::Kind::Artists, wanted),
                                     source->getName()});
        m_state->cache[wanted] = std::move(entry);

        const std::weak_ptr<State> weak = m_state;
        const service::Executor ui = m_ui;
        m_background([catalogues, wanted, weak, ui] {
            State::Entry done;
            done.pending = false;
            for (auto* source : catalogues) {
                try {
                    collect(*source, wanted, done.results);
                } catch (const std::exception& error) {
                    // One catalogue failing must not hide the others' hits.
                    done.failed = true;
                    done.results.push_back({search::EntityKind::Other, source->getName() + " is unavailable",
                                            error.what(),
                                            pageUri(source->getId(), catalogue::Kind::Artists, wanted),
                                            source->getName()});
                }
            }
            ui([weak, wanted, done]() mutable {
                const auto state = weak.lock();
                if (!state) return;
                done.finished = Clock::now();
                state->cache[wanted] = std::move(done);
                if (state->changed) state->changed();
            });
        });
        // Inline executors have answered by now.
        found = m_state->cache.find(wanted);
    }
    return found == m_state->cache.end() ? Results() : found->second.results;
}

} // namespace app
} // namespace space

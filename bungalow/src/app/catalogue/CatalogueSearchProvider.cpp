#include "app/catalogue/CatalogueSearchProvider.h"

#include "app/catalogue/CatalogueCache.h"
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
// How long an answer is shown without asking for it anew.
constexpr std::chrono::seconds kFreshFor{60};

std::string pageUri(const std::string& serviceId, catalogue::Kind kind, const std::string& query,
                    const std::string& artist = {}, const std::string& release = {}) {
    return catalogue::CatalogueUri{serviceId, kind, query, artist, release}.toString();
}

// Runs off the UI thread.
void collect(service::MusicCatalogueService& source, const std::string& query,
             catalogue::EntityRegistry* registry, Results& out) {
    const std::string id = source.getId();
    const std::string name = source.getName();
    int count = 0;
    for (const auto& artist : source.searchArtists(query)) {
        if (registry) registry->record(id, artist);
        if (artist.id.empty() || count >= kLimit) continue;
        ++count;
        out.push_back({search::EntityKind::Artist, artist.name, name,
                       pageUri(id, catalogue::Kind::Releases, {}, artist.id), name,
                       catalogue::artistUri(artist.isni)});
    }
    count = 0;
    for (const auto& release : source.searchReleases(query)) {
        if (registry) registry->record(id, release);
        if (release.id.empty() || count >= kLimit) continue;
        ++count;
        out.push_back({search::EntityKind::Release, release.title, release.artist,
                       pageUri(id, catalogue::Kind::Recordings, {}, {}, release.id), name,
                       catalogue::releaseUri(release.upc)});
    }
}

} // namespace

struct CatalogueSearchProvider::State {
    /// One catalogue's answer to one query.
    struct Answer {
        bool pending = true;
        bool failed = false;
        Clock::time_point finished;
        Results hits; // the latest known, which may be older than the question
        std::string error;
    };
    /// Query, then catalogue id.
    std::map<std::string, std::map<std::string, Answer>> cache;
    std::function<void()> changed;
};

CatalogueSearchProvider::CatalogueSearchProvider(Catalogues catalogues, service::Executor background,
                                                 service::Executor ui, std::function<void()> changed,
                                                 SPBnkStore* cache, catalogue::EntityRegistry* registry)
    : m_catalogues(std::move(catalogues)),
      m_background(std::move(background)),
      m_ui(std::move(ui)),
      m_cache(cache),
      m_registry(registry),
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

    if (m_state->cache.size() >= kCacheSize && !m_state->cache.count(wanted)) m_state->cache.clear();
    std::vector<service::MusicCatalogueService*> toAsk;
    {
        auto& answers = m_state->cache[wanted];
        for (auto* source : catalogues) {
            const auto found = answers.find(source->getId());
            if (found != answers.end()) {
                State::Answer& known = found->second;
                if (known.pending || Clock::now() - known.finished < (known.failed ? kRetryAfter : kFreshFor))
                    continue;
                known.pending = true;
            } else {
                State::Answer& waiting = answers[source->getId()];
                if (m_cache)
                    if (auto earlier = catalogue::loadHits(*m_cache, source->getId(), wanted))
                        waiting.hits = std::move(*earlier);
            }
            toAsk.push_back(source);
        }
    }

    // A task each, so one catalogue's hits show without waiting for the rest.
    for (auto* source : toAsk) {
        const std::weak_ptr<State> weak = m_state;
        const service::Executor ui = m_ui;
        SPBnkStore* cache = m_cache;
        catalogue::EntityRegistry* registry = m_registry;
        m_background([source, wanted, weak, ui, cache, registry] {
            State::Answer answer;
            answer.pending = false;
            const std::string id = source->getId();
            try {
                collect(*source, wanted, registry, answer.hits);
                if (cache) catalogue::storeHits(*cache, id, wanted, answer.hits);
            } catch (const std::exception& error) {
                answer.failed = true;
                answer.error = error.what();
            }
            ui([weak, wanted, id, answer]() mutable {
                const auto state = weak.lock();
                if (!state) return;
                answer.finished = Clock::now();
                State::Answer& slot = state->cache[wanted][id];
                // A failure doesn't take away what is already shown.
                if (answer.failed && !slot.hits.empty()) answer.hits = std::move(slot.hits);
                slot = std::move(answer);
                if (state->changed) state->changed();
            });
        });
    }

    // Read afresh: inline executors have answered by now.
    Results results;
    const auto& answers = m_state->cache[wanted];
    for (auto* source : catalogues) {
        const auto found = answers.find(source->getId());
        if (found == answers.end()) continue;
        const State::Answer& answer = found->second;
        results.insert(results.end(), answer.hits.begin(), answer.hits.end());
        const auto note = [&](const std::string& title, const std::string& detail) {
            results.push_back({search::EntityKind::Other, title, detail,
                               pageUri(source->getId(), catalogue::Kind::Artists, wanted),
                               source->getName()});
        };
        if (answer.pending && answer.hits.empty()) note("Searching " + source->getName() + "...", "");
        else if (!answer.pending && answer.failed) note(source->getName() + " is unavailable", answer.error);
    }
    return results;
}

} // namespace app
} // namespace space

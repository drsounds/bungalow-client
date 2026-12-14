#include "app/catalogue/CatalogueSearchProvider.h"

#include "app/catalogue/CatalogueUri.h"
#include "app/catalogue/EntityStore.h"
#include "app/library/EntityLinks.h"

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
        // The artist's page puts their releases together from every source.
        const std::string page = links::artistUri(artist.isni, artist.name);
        search::SearchResult hit{search::EntityKind::Artist, artist.name, "", page, name};
        hit.ref = page;
        out.push_back(std::move(hit));
    }
    count = 0;
    for (const auto& release : source.searchReleases(query)) {
        if (release.id.empty()) continue;
        if (count++ >= kLimit) break;
        // A release with a UPC opens as the release view, which puts it together from every source.
        const std::string page = links::releaseUri(release.upc);
        search::SearchResult hit{search::EntityKind::Release, release.title, "",
                                 page.empty() ? pageUri(id, catalogue::Kind::Recordings, {}, {}, release.id) : page,
                                 name};
        hit.artist = release.artist;
        hit.ref = page;
        catalogue::SourceRelease known;
        known.sourceId = id;
        known.sourceName = name;
        known.releaseId = release.id;
        known.upc = release.upc;
        known.title = release.title;
        known.artist = release.artist;
        known.releaseDate = release.releaseDate;
        known.coverArt = release.coverArtUri;
        catalogue::EntityStore::instance().storeListedRelease(known);
        out.push_back(std::move(hit));
    }
}

} // namespace

struct CatalogueSearchProvider::State {
    /// One catalogue's answer to one query.
    struct Answer {
        bool pending = true;
        bool failed = false;
        Clock::time_point finished;
        Results results;
    };
    /// Query, then catalogue id.
    std::map<std::string, std::map<std::string, Answer>> cache;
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

    if (m_state->cache.size() >= kCacheSize && !m_state->cache.count(wanted)) m_state->cache.clear();
    std::vector<service::MusicCatalogueService*> toAsk;
    {
        auto& answers = m_state->cache[wanted];
        for (auto* source : catalogues) {
            const auto found = answers.find(source->getId());
            const bool stale = found != answers.end() && !found->second.pending && found->second.failed &&
                               Clock::now() - found->second.finished >= kRetryAfter;
            if (found != answers.end() && !stale) continue;
            // Until the answer comes there is nothing to list; the results join when it does.
            answers[source->getId()] = State::Answer();
            toAsk.push_back(source);
        }
    }

    // A task each, so one catalogue's hits show without waiting for the rest.
    for (auto* source : toAsk) {
        const std::weak_ptr<State> weak = m_state;
        const service::Executor ui = m_ui;
        m_background([source, wanted, weak, ui] {
            State::Answer answer;
            answer.pending = false;
            const std::string id = source->getId();
            try {
                collect(*source, wanted, answer.results);
            } catch (const std::exception& error) {
                answer.failed = true;
                answer.results.push_back({search::EntityKind::Other, source->getName() + " is unavailable",
                                          error.what(), pageUri(id, catalogue::Kind::Artists, wanted),
                                          source->getName()});
            }
            ui([weak, wanted, id, answer]() mutable {
                const auto state = weak.lock();
                if (!state) return;
                answer.finished = Clock::now();
                state->cache[wanted][id] = std::move(answer);
                if (state->changed) state->changed();
            });
        });
    }

    // Read afresh: inline executors have answered by now.
    Results results;
    const auto& answers = m_state->cache[wanted];
    for (auto* source : catalogues) {
        const auto found = answers.find(source->getId());
        if (found != answers.end())
            results.insert(results.end(), found->second.results.begin(), found->second.results.end());
    }
    return results;
}

} // namespace app
} // namespace space

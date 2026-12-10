#include "app/youtube/YouTubeSearchProvider.h"

#include "app/youtube/YouTubeMusicService.h"

#include <chrono>
#include <exception>
#include <map>

namespace space {
namespace app {
namespace youtube {
namespace {

using Clock = std::chrono::steady_clock;
using Results = std::vector<search::SearchResult>;

// Queries remembered before the cache starts over.
constexpr std::size_t kCacheSize = 32;
// How long a failed query is answered from the cache before it is retried.
constexpr std::chrono::seconds kRetryAfter{30};

/// A row saying how the search goes; it has no URI to activate.
search::SearchResult notice(const std::string& title, const std::string& detail) {
    return {search::EntityKind::Video, title, detail, "", "YouTube"};
}

} // namespace

struct YouTubeSearchProvider::State {
    struct Answer {
        bool pending = true;
        bool failed = false;
        Clock::time_point finished;
        Results results;
    };
    std::map<std::string, Answer> cache; // by query
    std::function<void()> changed;
};

YouTubeSearchProvider::YouTubeSearchProvider(Config config)
    : m_config(std::move(config)), m_state(std::make_shared<State>()) {
    if (!m_config.transport) m_config.transport = httpTransport();
    if (!m_config.apiKey) m_config.apiKey = [] { return std::string(); };
    if (!m_config.background) m_config.background = service::inlineExecutor();
    if (!m_config.ui) m_config.ui = service::inlineExecutor();
    m_state->changed = m_config.changed;
}

YouTubeSearchProvider::~YouTubeSearchProvider() = default;

std::vector<search::SearchResult> YouTubeSearchProvider::search(const std::string& query) {
    if (m_config.enabled && !m_config.enabled()) return {};
    const auto first = query.find_first_not_of(" \t");
    if (first == std::string::npos) return {};
    const std::string wanted = query.substr(first, query.find_last_not_of(" \t") - first + 1);

    const auto found = m_state->cache.find(wanted);
    if (found != m_state->cache.end()) {
        const State::Answer& answer = found->second;
        if (answer.pending || !answer.failed || Clock::now() - answer.finished < kRetryAfter)
            return answer.results;
    }

    if (m_state->cache.size() >= kCacheSize) m_state->cache.clear();
    // Until the answer comes there is nothing to list; the results join when it does.
    m_state->cache[wanted] = State::Answer();

    const std::weak_ptr<State> weak = m_state;
    const service::Executor ui = m_config.ui;
    const Transport transport = m_config.transport;
    const auto apiKey = m_config.apiKey;
    const std::string source = getName();
    // The worker gets its own copies; the provider may be gone before it is done.
    m_config.background([weak, ui, transport, apiKey, source, wanted] {
        State::Answer answer;
        answer.pending = false;
        try {
            for (const Video& video : youtube::search(wanted, apiKey(), transport)) {
                if (answer.results.size() >= kLimit) break;
                search::SearchResult hit{search::EntityKind::Video, video.title, source, kUriPrefix + video.id, source};
                hit.ref = videoUrl(video.id);   // dragged and copied as the regular YouTube link
                answer.results.push_back(std::move(hit));
            }
        } catch (const std::exception& error) {
            answer.failed = true;
            answer.results = {notice("YouTube is unavailable", error.what())};
        }
        ui([weak, wanted, answer]() mutable {
            const auto state = weak.lock();
            if (!state) return;
            answer.finished = Clock::now();
            state->cache[wanted] = std::move(answer);
            if (state->changed) state->changed();
        });
    });

    // Read afresh: inline executors have answered by now.
    return m_state->cache[wanted].results;
}

} // namespace youtube
} // namespace app
} // namespace space

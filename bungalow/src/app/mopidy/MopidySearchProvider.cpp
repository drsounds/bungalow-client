#include "app/mopidy/MopidySearchProvider.h"

#include "app/mopidy/MopidyMusicService.h"

#include <chrono>
#include <exception>
#include <map>

namespace space {
namespace app {
namespace mopidy {
namespace {

using Clock = std::chrono::steady_clock;
using Results = std::vector<search::SearchResult>;

constexpr std::size_t kCacheSize = 32;
// How long a failed query is answered from the cache before it is retried.
constexpr std::chrono::seconds kRetryAfter{30};

} // namespace

struct MopidySearchProvider::State {
    struct Answer {
        bool pending = true;
        bool failed = false;
        Clock::time_point finished;
        Results results;
    };
    std::map<std::string, Answer> cache; // by query
    std::function<void()> changed;
};

MopidySearchProvider::MopidySearchProvider(Config config)
    : m_config(std::move(config)), m_state(std::make_shared<State>()) {
    if (!m_config.background) m_config.background = service::inlineExecutor();
    if (!m_config.ui) m_config.ui = service::inlineExecutor();
    m_state->changed = m_config.changed;
}

MopidySearchProvider::~MopidySearchProvider() = default;

std::vector<search::SearchResult> MopidySearchProvider::search(const std::string& query) {
    if (!m_config.find || (m_config.enabled && !m_config.enabled())) return {};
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
    m_state->cache[wanted] = State::Answer();

    const std::weak_ptr<State> weak = m_state;
    const service::Executor ui = m_config.ui;
    const auto find = m_config.find;
    const std::string source = getName();
    m_config.background([weak, ui, find, source, wanted] {
        State::Answer answer;
        answer.pending = false;
        try {
            for (const Track& track : find(wanted)) {
                if (answer.results.size() >= kLimit) break;
                search::SearchResult hit{search::EntityKind::Track, track.title, track.artist,
                                         kUriPrefix + track.uri, source};
                hit.artist = track.artist;
                hit.release = track.album;
                answer.results.push_back(std::move(hit));
            }
        } catch (const std::exception&) {
            // Mopidy isn't running or is turned off in WSL: it has nothing to add.
            answer.failed = true;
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

} // namespace mopidy
} // namespace app
} // namespace space

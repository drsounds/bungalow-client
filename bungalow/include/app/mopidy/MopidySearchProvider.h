#pragma once

#include "app/mopidy/MopidyRpc.h"
#include "search/SearchProvider.h"
#include "service/BackgroundWorker.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace mopidy {

/// Contributes the tracks of a Mopidy server to the search view. Each
/// result's bungalow:mopidy:<track URI> plays that track.
///
/// Mopidy is a server that may be slow or absent, so search() never asks it
/// itself: a new query is fetched on the background executor while search()
/// answers with what it has. When the answer arrives it is cached and the
/// changed callback runs, so the search view can ask again. While Mopidy is
/// turned off in the settings the provider has no results at all.
///
/// search() is called on the UI thread.
class MopidySearchProvider : public search::SearchProvider {
public:
    static constexpr std::size_t kLimit = 8;

    struct Config {
        /// Finds the tracks for a query. Blocks; may throw. Called on the background executor.
        std::function<std::vector<Track>(const std::string& query)> find;
        /// Whether Mopidy is turned on. Called on the UI thread.
        std::function<bool()> enabled;
        service::Executor background = service::inlineExecutor();
        service::Executor ui = service::inlineExecutor();
        /// Runs on the UI thread when a late answer arrived.
        std::function<void()> changed;
    };

    explicit MopidySearchProvider(Config config);
    ~MopidySearchProvider() override;

    std::string getId() const override { return "search.mopidy"; }
    std::string getName() const override { return "Mopidy"; }
    std::vector<search::SearchResult> search(const std::string& query) override;

private:
    struct State;

    Config m_config;
    std::shared_ptr<State> m_state;
};

} // namespace mopidy
} // namespace app
} // namespace space

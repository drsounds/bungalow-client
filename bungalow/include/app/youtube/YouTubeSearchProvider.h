#pragma once

#include "app/youtube/YouTubeSearch.h"
#include "search/SearchProvider.h"
#include "service/BackgroundWorker.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace youtube {

/// Contributes YouTube videos to the search view (counterpart of
/// se.bungalow.app.youtube.YouTubeSearchProvider). Each result's
/// bungalow:youtube:<video id> URI plays that video.
///
/// YouTube is remote, so search() never asks it itself: a new query is fetched
/// on the background executor while search() answers with a "Searching
/// YouTube..." row. When the answer arrives it is cached and the changed
/// callback runs, so the search view can ask again.
///
/// search() is called on the UI thread.
class YouTubeSearchProvider : public search::SearchProvider {
public:
    /// Videos listed for a query.
    static constexpr std::size_t kLimit = 8;

    struct Config {
        Transport transport; // httpTransport() when empty
        /// The YouTube Data API key, "" for none. Called on the background executor.
        std::function<std::string()> apiKey;
        /// Whether YouTube is turned on; it lists nothing otherwise. Called on the UI thread.
        std::function<bool()> enabled;
        service::Executor background = service::inlineExecutor();
        service::Executor ui = service::inlineExecutor();
        /// Runs on the UI thread when a late answer arrived.
        std::function<void()> changed;
    };

    explicit YouTubeSearchProvider(Config config);
    ~YouTubeSearchProvider() override;

    std::string getId() const override { return "search.youtube"; }
    std::string getName() const override { return "YouTube"; }
    std::vector<search::SearchResult> search(const std::string& query) override;

private:
    struct State;

    Config m_config;
    // Fetches in flight hold it weakly, and are dropped once it is gone.
    std::shared_ptr<State> m_state;
};

} // namespace youtube
} // namespace app
} // namespace space

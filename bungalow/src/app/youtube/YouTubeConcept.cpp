#include "app/youtube/YouTubeConcept.h"

#include "ConfigView.h"
#include "app/AppContext.h"
#include "app/youtube/YouTubeMusicService.h"
#include "app/youtube/YouTubeSearchProvider.h"
#include "concept/ConceptContext.h"
#include "search/SearchManager.h"
#include "service/ServiceManager.h"

namespace space {
namespace app {
namespace youtube {

void YouTubeConcept::onActivate(concepts::ConceptContext& ctx) {
    auto* services = serviceManager();
    // Found by id: a Service turned off in the settings can be turned on again.
    if (!services || !dynamic_cast<YouTubeMusicService*>(services->get(YouTubeMusicService::kId))) return;

    search::SearchManager& searches = ctx.searchManager();
    YouTubeSearchProvider::Config config;
    config.apiKey = [] { return std::string(views::ConfigView::getYouTubeApiKey()); };
    config.enabled = [] {
        auto* manager = serviceManager();
        return manager && manager->isEnabled(YouTubeMusicService::kId);
    };
    config.background = catalogueExecutor();
    config.ui = uiExecutor();
    config.changed = [&searches] { searches.notifyChanged(); };
    ctx.registerSearchProvider(std::make_unique<YouTubeSearchProvider>(std::move(config)));
}

} // namespace youtube
} // namespace app
} // namespace space

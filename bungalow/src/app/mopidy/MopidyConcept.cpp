#include "app/mopidy/MopidyConcept.h"

#include "app/AppContext.h"
#include "app/mopidy/MopidyMusicService.h"
#include "app/mopidy/MopidySearchProvider.h"
#include "concept/ConceptContext.h"
#include "search/SearchManager.h"
#include "service/ServiceManager.h"

namespace space {
namespace app {
namespace mopidy {

void MopidyConcept::onActivate(concepts::ConceptContext& ctx) {
    auto* services = serviceManager();
    if (!services) return;
    // Found by id: a Service turned off in the settings can be turned on again.
    auto* mopidy = dynamic_cast<MopidyMusicService*>(services->get(MopidyMusicService::kId));
    if (!mopidy) return;

    search::SearchManager& searches = ctx.searchManager();
    MopidySearchProvider::Config config;
    config.find = [mopidy](const std::string& query) { return mopidy->search(query, false); };
    config.enabled = [] {
        auto* manager = serviceManager();
        return manager && manager->isEnabled(MopidyMusicService::kId);
    };
    config.background = catalogueExecutor();
    config.ui = uiExecutor();
    config.changed = [&searches] { searches.notifyChanged(); };
    ctx.registerSearchProvider(std::make_unique<MopidySearchProvider>(std::move(config)));
}

} // namespace mopidy
} // namespace app
} // namespace space

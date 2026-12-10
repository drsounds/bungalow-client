#include "app/BuiltinRegistry.h"

#include "app/accounts/AccountsFeature.h"
#include "app/catalogue/CatalogueConcept.h"
#include "app/database/DatabaseFeature.h"
#include "app/downloads/DownloadsFeature.h"
#include "app/library/LibraryConcept.h"
#include "app/mopidy/MopidyConcept.h"
#include "app/music/MusicConcept.h"
#include "app/playlist/PlaylistConcept.h"
#include "app/search/SearchConcept.h"
#include "app/settings/SettingsFeature.h"
#include "app/start/StartFeature.h"
#include "app/web/WebConcept.h"
#include "app/youtube/YouTubeConcept.h"

#include "concept/ConceptManager.h"
#include "feature/FeatureManager.h"

namespace space {
namespace app {

void registerBuiltins(feature::FeatureManager& features, concepts::ConceptManager& concepts) {
    features.registerAspect(std::make_unique<StartFeature>());
    features.registerAspect(std::make_unique<SettingsFeature>());
    concepts.registerAspect(std::make_unique<LibraryConcept>());
    concepts.registerAspect(std::make_unique<MusicConcept>());
    // Before the catalogues: they share a worker, and a slow one would hold
    // up the video search.
    concepts.registerAspect(std::make_unique<youtube::YouTubeConcept>());
    concepts.registerAspect(std::make_unique<mopidy::MopidyConcept>());
    concepts.registerAspect(std::make_unique<CatalogueConcept>());
    features.registerAspect(std::make_unique<DownloadsFeature>());
    features.registerAspect(std::make_unique<AccountsFeature>());
    features.registerAspect(std::make_unique<DatabaseFeature>());
    concepts.registerAspect(std::make_unique<WebConcept>());
    concepts.registerAspect(std::make_unique<SearchConcept>());
    // Last, so the rootlist comes after every other sidebar entry.
    concepts.registerAspect(std::make_unique<PlaylistConcept>());
}

} // namespace app
} // namespace space

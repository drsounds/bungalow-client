#include "app/catalogue/CatalogueConcept.h"

#include "app/AppContext.h"
#include "app/catalogue/CatalogueSearchProvider.h"
#include "app/catalogue/CatalogueViews.h"
#include "app/catalogue/ArtistView.h"
#include "app/catalogue/ReleaseView.h"
#include "concept/ConceptContext.h"
#include "feature/Feature.h"
#include "search/SearchManager.h"
#include "service/ServiceManager.h"

namespace space {
namespace app {
namespace {

std::vector<service::MusicCatalogueService*> installedCatalogues() {
    auto* services = serviceManager();
    return services ? services->getServices<service::MusicCatalogueService>()
                    : std::vector<service::MusicCatalogueService*>();
}

class CataloguesFeature : public feature::Feature {
public:
    std::string getId() const override { return "catalogs"; }
    std::string getName() const override { return "Catalogs"; }

    std::vector<navigation::SidebarNode> getSidebarNodes() const override {
        navigation::SidebarNode section("CATALOGS");
        for (auto* source : installedCatalogues()) {
            const auto uri = [&](catalogue::Kind kind) {
                return catalogue::CatalogueUri{source->getId(), kind, {}, {}, {}}.toString();
            };
            const auto page = [&](const char* label, catalogue::Kind kind) {
                navigation::SidebarNode node(label, uri(kind));
                node.setIconPath("icons/MusicNote.svg");
                return node;
            };
            navigation::SidebarNode item(source->getName(), uri(catalogue::Kind::Artists));
            const std::string icon = source->getIconPath();
            item.setIconPath(icon.empty() ? "icons/WebPage.svg" : icon).setExpanded(true);
            item.addChild(page("Artists", catalogue::Kind::Artists));
            item.addChild(page("Releases", catalogue::Kind::Releases));
            item.addChild(page("Recordings", catalogue::Kind::Recordings));
            section.addChild(std::move(item));
        }
        if (section.isLeaf()) return {};
        return {section};
    }
};

} // namespace

void CatalogueConcept::onActivate(concepts::ConceptContext& ctx) {
    SPViewStackElement* viewStack = ctx.viewStack();
    Database* library = database();
    const service::Executor background = catalogueExecutor();
    const service::Executor ui = uiExecutor();
    ctx.registerView(new catalogue::ArtistsCatalogueView(viewStack, library, background, ui));
    ctx.registerView(new catalogue::ReleasesCatalogueView(viewStack, library, background, ui));
    ctx.registerView(new catalogue::RecordingsCatalogueView(viewStack, library, background, ui));
    ctx.registerView(new catalogue::ReleaseView(viewStack, library, background, ui, &installedCatalogues));
    ctx.registerView(new catalogue::ArtistView(viewStack, library, background, ui, &installedCatalogues));
    ctx.registerFeature(std::make_unique<CataloguesFeature>());

    search::SearchManager& searches = ctx.searchManager();
    ctx.registerSearchProvider(std::make_unique<CatalogueSearchProvider>(
        &installedCatalogues, background, ui, [&searches] { searches.notifyChanged(); }));
}

} // namespace app
} // namespace space

#include "app/music/MusicConcept.h"
#include "app/music/ProductionView.h"
#include "app/AppContext.h"
#include "concept/ConceptContext.h"
#include "feature/Feature.h"

namespace space::app {
namespace {

class ProductionFeature : public feature::Feature {
public:
    std::string getId() const override { return "production"; }
    std::string getName() const override { return "Production"; }

    std::vector<SPViewElement*> createViews(SPViewStackElement* stack) override {
        return {
            new views::ProductionView(stack, database(), SPProductionKind::Project),
            new views::ProductionView(stack, database(), SPProductionKind::Composition),
            new views::ProductionView(stack, database(), SPProductionKind::Melody),
            new views::ProductionView(stack, database(), SPProductionKind::Lyrics),
            new views::ProductionView(stack, database(), SPProductionKind::Work),
        };
    }

    std::vector<navigation::SidebarNode> getSidebarNodes() const override {
        navigation::SidebarNode production("Production", "bungalow:music:production:projects");
        production.setIconPath("icons/MusicNote.svg");
        production.addChild(navigation::SidebarNode("Projects", "bungalow:music:production:projects"));
        production.addChild(navigation::SidebarNode("Compositions", "bungalow:music:production:compositions"));
        production.addChild(navigation::SidebarNode("Melodies", "bungalow:music:production:melodies"));
        production.addChild(navigation::SidebarNode("Lyrics", "bungalow:music:production:lyrics"));
        production.addChild(navigation::SidebarNode("Works", "bungalow:music:production:works"));
        navigation::SidebarNode section("MUSIC");
        section.addChild(production);
        return {section};
    }
};

} // namespace

void MusicConcept::onActivate(concepts::ConceptContext& ctx) {
    ctx.registerFeature(std::make_unique<ProductionFeature>());
}

} // namespace space::app

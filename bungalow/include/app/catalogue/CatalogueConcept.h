#pragma once

#include "concept/Concept.h"

#include <string>

namespace space {
namespace app {

/// Browsing remote music catalogues: the CATALOGS sidebar section with an
/// entry per installed MusicCatalogueService (MusicBrainz, plugins, …), the
/// artists, releases and recordings views they share, and a search provider
/// over all of them.
class CatalogueConcept : public concepts::Concept {
public:
    std::string getId() const override { return "catalogs"; }
    std::string getName() const override { return "Catalogs"; }
    void onActivate(concepts::ConceptContext& ctx) override;
};

} // namespace app
} // namespace space

#pragma once

#include "concept/Concept.h"

#include <string>

namespace space {
namespace app {

/// Browsing remote music catalogues: the CATALOGS sidebar section with an
/// entry per installed MusicCatalogueService (MusicBrainz, plugins, …), the
/// artists, releases and recordings views they share, a search provider over
/// all of them, and the release view (bungalow:upc:<code>) that assembles one
/// release from the library and every catalogue.
class CatalogueConcept : public concepts::Concept {
public:
    std::string getId() const override { return "catalogs"; }
    std::string getName() const override { return "Catalogs"; }
    void onActivate(concepts::ConceptContext& ctx) override;
};

} // namespace app
} // namespace space

#pragma once

#include "concept/Concept.h"

#include <string>

namespace space {
namespace app {
namespace mopidy {

/// Mopidy tracks in the search view. It contributes nothing where the Mopidy
/// Service isn't registered.
class MopidyConcept : public concepts::Concept {
public:
    std::string getId() const override { return "mopidy"; }
    std::string getName() const override { return "Mopidy"; }
    void onActivate(concepts::ConceptContext& ctx) override;
};

} // namespace mopidy
} // namespace app
} // namespace space

#pragma once

#include "concept/Concept.h"

#include <string>

namespace space {
namespace app {
namespace youtube {

/// YouTube videos in the search view. It contributes nothing where the
/// YouTube Service isn't registered, as in builds without the embedded
/// browser, since nothing could play them.
class YouTubeConcept : public concepts::Concept {
public:
    std::string getId() const override { return "youtube"; }
    std::string getName() const override { return "YouTube"; }
    void onActivate(concepts::ConceptContext& ctx) override;
};

} // namespace youtube
} // namespace app
} // namespace space

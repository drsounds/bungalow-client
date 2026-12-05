#pragma once

#include "concept/Concept.h"

namespace space::app {

class MusicConcept : public concepts::Concept {
public:
    std::string getId() const override { return "music"; }
    std::string getName() const override { return "Music"; }
    std::string getIconPath() const override { return "icons/MusicNote.svg"; }
    void onActivate(concepts::ConceptContext& ctx) override;
};

} // namespace space::app

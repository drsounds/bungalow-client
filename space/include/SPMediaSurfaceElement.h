#pragma once

#include "SPElement.h"

namespace space {

class SPMediaView;

/// The area where the playing media's native view is shown: it places
/// SPApplicationContext::getMediaView() over itself, and hides it again when
/// there is none.
class SPMediaSurfaceElement : public SPElement {
public:
    explicit SPMediaSurfaceElement(SPElement* parent);

    string getType() override { return "mediasurface"; }

    using SPElement::paint;
    void paint(int x, int y, SPGraphicsContext* gc) override;

private:
    SPMediaView* m_shown = nullptr; // the view placed by the last paint
};

} // namespace space

#include "SPMediaSurfaceElement.h"

#include "SPApplicationContext.h"
#include "SPMediaView.h"

namespace space {

SPMediaSurfaceElement::SPMediaSurfaceElement(SPElement* parent) : SPElement(parent) {
    this->setTagName("mediasurface");
}

// Absolute bounds are only known once painted, so the native view is placed
// from here; layout changes and playback changes both end in a repaint.
void SPMediaSurfaceElement::paint(int x, int y, SPGraphicsContext* gc) {
    SPElement::paint(x, y, gc);

    auto* app = SPApplicationContext::current();
    if (!app) {
        m_shown = nullptr; // shutting down: the view may be gone already
        return;
    }
    SPMediaView* view = isVisible() ? app->getMediaView() : nullptr;
    if (m_shown && m_shown != view) m_shown->setVisible(false);
    m_shown = view;
    if (!view) return;

    const auto bounds = getAbsoluteBounds();
    view->setBounds(bounds.x, bounds.y, bounds.width, bounds.height);
    view->setVisible(bounds.width > 0 && bounds.height > 0);
}

} // namespace space

#include "SPNowPlayingBarElement.h"

#include "SPTextElement.h"
#include "SPGraphicsContext.h"
#include "SPImage.h"
#include "SPPlaybackEventArgs.h"
#include "SPApplicationContext.h"
#include "SPNowPlayingBarHeaderElement.h"
#include "SPMediaSurfaceElement.h"
#include <algorithm>
#ifdef BUNGALOW_ENABLE_PLAYER_CANVAS
#include "SPPlayerCanvasElement.h"
#endif

namespace space {

// ── Construction ──────────────────────────────────────────────────────────────

SPNowPlayingBarElement::SPNowPlayingBarElement(SPElement* parent)
    : SPVBoxElement(parent)
{
    this->setTagName("nowplayingbar");
    this->setPadding({ 0, 0, 0, 0 });
    this->setGap(4);
    this->setHeight(128 + 64);
    m_header = new SPNowPlayingBarHeaderElement(this);
this->appendChild(m_header);

#ifdef BUNGALOW_ENABLE_PLAYER_CANVAS
    m_playerCanvas = new views::SPPlayerCanvasElement(this);
    m_playerCanvas->setHeight(128); // hidden until we have cover art to show
    m_playerCanvas->setFlex(1);

    this->appendChild(m_playerCanvas);

    // Rebuild the parameter panel whenever the active implementation changes.
    m_playerCanvas->addEventListener(
        "implementationChanged",
        reinterpret_cast<SPCallback>(&SPNowPlayingBarElement::onPlaybackChanged),
        this,
        nullptr
    );
#else
    m_mediaSurface = new SPMediaSurfaceElement(this);
    m_mediaSurface->setFlex(1);
    this->appendChild(m_mediaSurface);
#endif

    // ── Subscribe to playback events ───────────────────────────────────────
    if (auto* app = SPApplicationContext::current()) {
        app->getPlaybackEvents().addEventListener(
            "playback:changed",
            reinterpret_cast<SPCallback>(&SPNowPlayingBarElement::onPlaybackChanged),
            this,
            nullptr);
    }
}

SPNowPlayingBarElement::~SPNowPlayingBarElement() {
    delete m_header;
    delete m_mediaSurface;
#ifdef BUNGALOW_ENABLE_PLAYER_CANVAS
    delete m_playerCanvas;
#endif
}

// ── Playback event handler ────────────────────────────────────────────────────

int SPNowPlayingBarElement::onPlaybackChanged(SPObject* /*sender*/, SPEventArgs* args) {
    auto* pba = dynamic_cast<SPPlaybackStateEventArgs*>(args);
    if (!pba) return 0;

    auto* app = SPApplicationContext::current();
    if (!app) return 0;

    // m_playerCanvas->setPlaybackState(pba->isPlaying(), pba->getPositionMs(), pba->getDurationMs());

    this->invalidate();
    return 0;
}

void SPNowPlayingBarElement::pack() {
    // The area below the header is square (1:1 with the pane's width), so the
    // bar's total height tracks the width plus whatever room the heading needs.
    const int headerHeight = (m_header ? m_header->getHeight() : 0) + this->getGap();
    SPElement* parent = this->getParentElement();
    int cover = this->getWidth();
    if (parent && parent->getHeight() > 0)
        cover = (std::min)(cover, (std::max)(0, parent->getHeight() - headerHeight - kMinHeightAbove));
    if (this->getHeight() != headerHeight + cover) {
        this->setHeight(headerHeight + cover);
        // The sidebar laid itself out with the old height: do it again, which
        // comes back here with the new one.
        if (parent) {
            parent->pack();
            return;
        }
    }
    SPVBoxElement::pack();
}

// ── Rendering ─────────────────────────────────────────────────────────────────

void SPNowPlayingBarElement::paint(int x, int y, SPGraphicsContext* gc) {
    // Draw background and text children via the parent implementation.
    SPVBoxElement::paint(x, y, gc);
}

} // namespace space

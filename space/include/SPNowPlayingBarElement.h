#pragma once

#include "SPVBoxElement.h"
#include <string>

namespace space {

class SPTextElement;
class SPObject;
class SPEventArgs;
class SPImage;
class SPGraphicsContext;
class SPNowPlayingBarHeaderElement;
class SPMediaSurfaceElement;

namespace views {
    class SPPlayerCanvasElement;
}

/// Sidebar widget that shows the currently playing track.
/// Layout (top → bottom): title header, then a square cover art area, where a
/// playing video is shown.
/// Subscribes to BungalowApp's "playback:changed" observable.
class SPNowPlayingBarElement : public SPVBoxElement
{
public:
    explicit SPNowPlayingBarElement(SPElement* parent);
    ~SPNowPlayingBarElement() override;

    string getType() override { return "nowplayingbar"; }

    void pack() override;

    void paint(int x, int y, SPGraphicsContext* gc) override;

    /// Called when BungalowApp dispatches a "playback:changed" event.
    int onPlaybackChanged(SPObject* sender, SPEventArgs* args);

private:
    std::string m_coverArtPath;
    SPImage* m_cachedImage = nullptr;
    views::SPPlayerCanvasElement* m_playerCanvas = nullptr;
    SPNowPlayingBarHeaderElement *m_header = nullptr;
    SPMediaSurfaceElement* m_mediaSurface = nullptr;
    // Left for the rest of the sidebar when it is too short for a square.
    static constexpr int kMinHeightAbove = 200;
};

} // namespace space

#ifndef SP_YOUTUBE_PLAYER_H
#define SP_YOUTUBE_PLAYER_H

#include "SPMediaView.h"

#include <functional>
#include <memory>
#include <string>

namespace space {
    class SPElement;

    /// An embedded YouTube player: a native video view that plays one video at
    /// a time through YouTube's IFrame Player API. Backends provide
    /// createEmbeddedYouTubePlayer().
    ///
    /// All methods must be called on the UI thread, and all callbacks are
    /// delivered on the UI thread. Callbacks stop once the player is destroyed.
    class SPYouTubePlayer : public SPMediaView {
    public:
        /// The IFrame API's player states.
        enum State { kEnded = 0, kPlaying = 1, kPaused = 2, kBuffering = 3 };

        struct Callbacks {
            std::function<void(const std::string& videoId, int state)> stateChanged;
            std::function<void(const std::string& videoId, int positionMs, int durationMs)> timeChanged;
            /// The video can't be played (removed, not embeddable, ...); code
            /// is the IFrame API's error code.
            std::function<void(const std::string& videoId, int code)> failed;
            /// The player tried to open a page, such as "Watch on YouTube".
            std::function<void(const std::string& url)> externalUrlRequested;
        };

        /// Replaces the video; autoplay false only cues it. Commands given
        /// while the player is still starting are applied once it is ready.
        virtual void load(const std::string& videoId, bool autoplay) = 0;
        virtual void play() = 0;
        virtual void pause() = 0;
        virtual void seek(int positionMs) = 0;
    };

    /// Implemented by the CEF host. host is the element whose native window the
    /// player is parented to. Returns nullptr if no player is available.
    std::unique_ptr<SPYouTubePlayer> createEmbeddedYouTubePlayer(SPElement* host,
                                                                 SPYouTubePlayer::Callbacks callbacks);
}

#endif

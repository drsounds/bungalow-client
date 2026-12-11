#ifndef SP_APPLICATION_CONTEXT_H
#define SP_APPLICATION_CONTEXT_H

#include "SPObservable.h"
#include "SpaceExport.h"

#include <string>

namespace space {
    class SPMediaView;

    class SPApplicationContext {
    public:
        virtual ~SPApplicationContext() = default;
        virtual SPObservable& getPlaybackEvents() = 0;
        virtual bool hasCurrentPlayable() const = 0;
        virtual std::string currentPlayableUri() const = 0;
        virtual const std::string& getTrackTitle() const = 0;
        virtual const std::string& getArtistName() const = 0;
        virtual void seekTo(int positionMs) = 0;
        virtual void togglePlayPause() = 0;
        virtual void playbackPrev() = 0;
        virtual void playbackNext() = 0;
        /// Whether playUri() can play uri, e.g. bungalow:track:<id> or a
        /// URI one of the media services accepts.
        virtual bool canPlayUri(const std::string& /*uri*/) const { return false; }
        virtual void playUri(const std::string& /*uri*/) {}
        /// playUri() for an item picked by name, such as a search result: the
        /// title is shown while it plays.
        virtual void playItem(const std::string& uri, const std::string& /*title*/) { playUri(uri); }
        /// The native view of what is playing, such as a video, or nullptr.
        virtual SPMediaView* getMediaView() { return nullptr; }

        static SPApplicationContext* current() { return currentContext; }
        static void setCurrent(SPApplicationContext* context) {
            currentContext = context;
        }

    private:
        static SPACE_DATA SPApplicationContext* currentContext; // SPApplicationContext.cpp
    };
}

#endif

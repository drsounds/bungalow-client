#pragma once

#include "app/youtube/YouTubeSearch.h"
#include "service/BackgroundWorker.h"
#include "service/MusicService.h"

#include "SPYouTubePlayer.h"

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace youtube {

/// bungalow:youtube:<video id or search text>
inline const std::string kUriPrefix = "bungalow:youtube:";

/// Streams tracks from YouTube through an embedded player (counterpart of
/// se.bungalow.app.youtube.YouTubeMusicService).
///
/// It is a fallback resolver: YouTube has no ISRC lookup, but any titled track
/// can be searched for by title and artist, so register it after the Services
/// with an exact match. The "Play with..." chooser gets the top search results,
/// each a specific video.
///
/// Searches block, so loadUri() with search text and loadByTitleArtist() ask
/// on the background executor and start the first result when it arrives; a
/// video YouTube refuses to play gives way to the next one. Failures arriving
/// later are reported with the Error state.
///
/// Lookups may run on any thread; everything else belongs on the UI thread.
class YouTubeMusicService : public service::MusicService {
public:
    static constexpr const char* kId = "youtube";
    /// Search results offered in the chooser.
    static constexpr std::size_t kChooserLimit = 5;

    struct Config {
        /// Makes the player on the first load; may return nullptr.
        std::function<std::unique_ptr<SPYouTubePlayer>(SPYouTubePlayer::Callbacks)> createPlayer;
        Transport transport; // httpTransport() when empty
        /// The YouTube Data API key, "" for none. Called on any thread.
        std::function<std::string()> apiKey;
        service::Executor background = service::inlineExecutor();
        service::Executor ui = service::inlineExecutor();
        /// Opens a page the player asked for.
        std::function<void(const std::string& url)> openUrl;
    };

    explicit YouTubeMusicService(Config config);
    ~YouTubeMusicService() override;

    std::string getId() const override   { return kId; }
    std::string getName() const override { return "YouTube"; }
    std::string getIconPath() const override { return "icons/WebPage.svg"; }

    /// The video view, or nullptr before anything was loaded.
    SPMediaView* view() const { return m_player.get(); }

    // ── MediaService ───────────────────────────────────────────────────────

    bool acceptsUri(const std::string& uri) const override;
    void loadUri(const std::string& uri) override;
    void play() override;
    void pause() override;
    void stop() override;
    void seek(int positionMs) override;

    /// Reaches getDurationMs() only once the video has ended.
    int getPositionMs() const override;
    int getDurationMs() const override { return m_durationMs; }

    // ── MusicService ───────────────────────────────────────────────────────

    /// Nothing: YouTube can't be asked for an ISRC.
    std::optional<Candidate> lookup(const std::string& isrc) override;
    /// Any title counts, without asking YouTube; it is searched on loading.
    std::optional<Candidate> lookupByTitleArtist(const std::string& title,
                                                 const std::string& artist) override;
    /// The top search results. Blocks.
    std::vector<Candidate> findCandidates(const std::string& isrc, const std::string& title,
                                          const std::string& artist) override;
    void loadByTitleArtist(const std::string& title, const std::string& artist) override;

private:
    /// Forgets the loaded track and moves to Loading. False without a player.
    bool beginLoad();
    void loadQuery(const std::string& query);
    void startVideo(std::size_t index);
    bool isCurrent(const std::string& videoId) const;

    void onPlayerState(const std::string& videoId, int state);
    void onPlayerTime(const std::string& videoId, int positionMs, int durationMs);
    void onPlayerFailed(const std::string& videoId, int code);

    Config m_config;
    std::unique_ptr<SPYouTubePlayer> m_player;
    std::vector<std::string> m_videos; // candidates for the loaded track
    std::size_t m_index = 0;
    bool m_wantPlay = false;
    bool m_ended = false;
    int m_positionMs = 0;
    int m_durationMs = 0;
    std::uint64_t m_generation = 0; // bumped by every load; older searches are dropped
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace youtube
} // namespace app
} // namespace space

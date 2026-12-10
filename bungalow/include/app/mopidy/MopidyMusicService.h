#pragma once

#include "app/mopidy/MopidyRpc.h"
#include "service/BackgroundWorker.h"
#include "service/MusicService.h"

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace space {
namespace app {
namespace mopidy {

/// bungalow:mopidy:<Mopidy track URI>, e.g. bungalow:mopidy:local:track:a.mp3
inline const std::string kUriPrefix = "bungalow:mopidy:";

/// Plays through a Mopidy music server (https://mopidy.com), which on Windows
/// runs inside WSL. Mopidy does the decoding and the audio output itself;
/// this drives it over its JSON-RPC API, and so can play whatever its
/// extensions can: local files, Spotify, SoundCloud, Tidal, …
///
/// Mopidy has no ISRC lookup, so tracks are found by searching its library
/// for the title and artist. The "Play with..." chooser lists the matches,
/// each a specific Mopidy track.
///
/// Every call to Mopidy blocks, so the transport commands and the searches
/// run on the background executor and report back on the UI thread. While a
/// track is loaded a thread polls Mopidy for its position and state, which is
/// how the end of a track and changes made from another Mopidy client are
/// noticed.
///
/// If Mopidy can't be reached when it is needed to play, Config::ensureRunning
/// is asked to start it, and then waited for. Searches made only to show what
/// is available never start it.
///
/// Lookups may run on any thread; everything else belongs on the UI thread.
class MopidyMusicService : public service::MusicService {
public:
    static constexpr const char* kId = "mopidy";
    /// Search results offered in the chooser.
    static constexpr std::size_t kChooserLimit = 8;

    struct Config {
        /// The JSON-RPC URL, kDefaultEndpoint when empty. Called on any thread.
        std::function<std::string()> endpoint;
        Transport transport; // httpTransport() when empty
        /// Starts Mopidy, e.g. inside WSL. Returns false when it can't be
        /// started. Called on a background thread, at most once every
        /// kRestartInterval; the service then waits for Mopidy to answer.
        std::function<bool()> ensureRunning;
        /// How long to wait for a started Mopidy to answer.
        std::chrono::milliseconds startupTimeout{20000};
        std::chrono::milliseconds pollInterval{500};
        /// How long a track that was told to play may go on not playing
        /// before that is reported as an error.
        std::chrono::milliseconds startTimeout{5000};
        service::Executor background = service::inlineExecutor();
        service::Executor ui = service::inlineExecutor();
    };

    static constexpr std::chrono::seconds kRestartInterval{30};

    explicit MopidyMusicService(Config config);
    ~MopidyMusicService() override;

    std::string getId() const override   { return kId; }
    std::string getName() const override { return "Mopidy"; }
    std::string getIconPath() const override { return "icons/WebPage.svg"; }
    /// Needs a Mopidy to talk to, so the user turns it on.
    bool isEnabledByDefault() const override { return false; }

    // ── MediaService ───────────────────────────────────────────────────────

    bool acceptsUri(const std::string& uri) const override;
    void loadUri(const std::string& uri) override;
    void play() override;
    void pause() override;
    void stop() override;
    void seek(int positionMs) override;

    int getPositionMs() const override;
    int getDurationMs() const override { return m_durationMs; }

    // ── MusicService ───────────────────────────────────────────────────────

    /// Nothing: Mopidy can't be asked for an ISRC.
    std::optional<Candidate> lookup(const std::string& isrc) override;
    /// The best match for the title and artist in Mopidy's library. Blocks,
    /// and never starts Mopidy.
    std::optional<Candidate> lookupByTitleArtist(const std::string& title,
                                                 const std::string& artist) override;
    /// The matches in Mopidy's library. Blocks.
    std::vector<Candidate> findCandidates(const std::string& isrc, const std::string& title,
                                          const std::string& artist) override;
    void loadByTitleArtist(const std::string& title, const std::string& artist) override;

    /// Tracks matching free text, best first. Blocks; throws std::runtime_error
    /// when Mopidy can't be asked. @p mayStart lets it start Mopidy.
    std::vector<Track> search(const std::string& text, bool mayStart = false);

private:
    struct Core;
    using Clock = std::chrono::steady_clock;

    bool beginLoad();
    /// Adds the track that @p pick (run on the background executor) names to
    /// Mopidy's tracklist, ready to play.
    void load(std::function<std::string(Core&)> pick);
    void command(const std::string& method, nlohmann::json params = nullptr);
    void sendPlay();
    void onLoaded(std::uint64_t generation, long long tlid, const Track& track);
    void onFailed(std::uint64_t generation, const std::string& message);
    void onPolled(std::uint64_t generation, Clock::time_point askedAt, bool ok, const std::string& state,
                  int positionMs);

    void startPolling();
    void setPolling(bool active);
    void pollLoop();

    Config m_config;
    std::shared_ptr<Core> m_core;

    // UI thread.
    bool m_loaded = false;        // the track is in Mopidy's tracklist
    long long m_tlid = -1;
    bool m_wantPlay = false;
    bool m_started = false;       // Mopidy has begun the track: pausing it can be resumed
    bool m_sawPlaying = false;    // a poll saw it play, so "stopped" means it ended
    bool m_ended = false;
    int m_positionMs = 0;
    Clock::time_point m_positionAt;
    int m_durationMs = 0;
    int m_failedPolls = 0;
    // What polling says is only news when it was asked after the last
    // command was carried out, and none is still on its way.
    int m_pendingCommands = 0;
    Clock::time_point m_commandsDoneAt;
    Clock::time_point m_playSentAt;
    std::uint64_t m_generation = 0;   // bumped by every load; older answers are dropped
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);

    // Polling thread.
    std::mutex m_pollMutex;
    std::condition_variable m_pollWake;
    bool m_pollActive = false;
    bool m_pollQuit = false;
    std::uint64_t m_pollGeneration = 0;
    std::thread m_pollThread; // last, so it starts after the rest
};

} // namespace mopidy
} // namespace app
} // namespace space

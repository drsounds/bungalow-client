#include "app/youtube/YouTubeMusicService.h"

#include <algorithm>
#include <exception>
#include <utility>

namespace space {
namespace app {
namespace youtube {
namespace {

std::string queryFor(const std::string& title, const std::string& artist) {
    return artist.empty() ? title : artist + " " + title;
}

bool isBlank(const std::string& value) {
    return value.find_first_not_of(" \t\r\n") == std::string::npos;
}

} // namespace

YouTubeMusicService::YouTubeMusicService(Config config) : m_config(std::move(config)) {
    if (!m_config.transport) m_config.transport = httpTransport();
    if (!m_config.apiKey) m_config.apiKey = [] { return std::string(); };
    if (!m_config.background) m_config.background = service::inlineExecutor();
    if (!m_config.ui) m_config.ui = service::inlineExecutor();
}

YouTubeMusicService::~YouTubeMusicService() = default;

// ── Resolution ────────────────────────────────────────────────────────────────

std::optional<service::MusicService::Candidate> YouTubeMusicService::lookup(const std::string&) {
    return std::nullopt;
}

std::optional<service::MusicService::Candidate> YouTubeMusicService::lookupByTitleArtist(
    const std::string& title, const std::string& artist) {
    if (isBlank(title)) return std::nullopt;
    return Candidate{{}, title, artist, false};
}

std::vector<service::MusicService::Candidate> YouTubeMusicService::findCandidates(
    const std::string&, const std::string& title, const std::string& artist) {
    std::vector<Candidate> candidates;
    if (isBlank(title)) return candidates;
    for (const Video& video : search(queryFor(title, artist), m_config.apiKey(), m_config.transport)) {
        if (candidates.size() >= kChooserLimit) break;
        candidates.push_back(Candidate{kUriPrefix + video.id, video.title, {}, false});
    }
    return candidates;
}

// ── Loading ───────────────────────────────────────────────────────────────────

bool YouTubeMusicService::acceptsUri(const std::string& uri) const {
    // A regular YouTube link plays the video it names.
    if (!videoIdFromUrl(uri).empty()) return true;
    return uri.size() > kUriPrefix.size() && uri.compare(0, kUriPrefix.size(), kUriPrefix) == 0;
}

bool YouTubeMusicService::beginLoad() {
    ++m_generation;
    // Silences the previous video while the next one is searched for.
    if (m_player && !m_videos.empty()) m_player->pause();
    m_videos.clear();
    m_index = 0;
    m_wantPlay = false;
    m_ended = false;
    m_positionMs = 0;
    m_durationMs = 0;
    setPlaybackState(PlaybackState::Loading);

    if (!m_player && m_config.createPlayer) {
        SPYouTubePlayer::Callbacks callbacks;
        callbacks.stateChanged = [this](const std::string& id, int state) { onPlayerState(id, state); };
        callbacks.timeChanged = [this](const std::string& id, int position, int duration) {
            onPlayerTime(id, position, duration);
        };
        callbacks.failed = [this](const std::string& id, int code) { onPlayerFailed(id, code); };
        callbacks.externalUrlRequested = m_config.openUrl;
        m_player = m_config.createPlayer(std::move(callbacks));
    }
    if (m_player) return true;
    fireError("The YouTube player is not available");
    return false;
}

void YouTubeMusicService::loadUri(const std::string& uri) {
    if (!acceptsUri(uri)) {
        fireError("Not a YouTube track: " + uri);
        return;
    }
    if (!beginLoad()) return;
    const std::string linked = videoIdFromUrl(uri);
    const std::string rest = linked.empty() ? uri.substr(kUriPrefix.size()) : linked;
    if (isVideoId(rest)) {
        m_videos = {rest};
        startVideo(0);
    } else {
        loadQuery(rest);
    }
}

void YouTubeMusicService::loadByTitleArtist(const std::string& title, const std::string& artist) {
    if (beginLoad()) loadQuery(queryFor(title, artist));
}

void YouTubeMusicService::loadQuery(const std::string& query) {
    const std::uint64_t generation = m_generation;
    const std::weak_ptr<bool> alive = m_alive;
    const service::Executor ui = m_config.ui;
    const Transport transport = m_config.transport;
    const auto apiKey = m_config.apiKey;
    // The worker gets its own copies; the service may be gone before it is done.
    m_config.background([this, alive, ui, transport, apiKey, query, generation] {
        std::vector<std::string> ids;
        std::string error;
        try {
            for (const Video& video : search(query, apiKey(), transport))
                ids.push_back(video.id);
            if (ids.empty()) error = "Couldn't find \"" + query + "\" on YouTube";
        } catch (const std::exception& e) {
            error = e.what();
        }
        ui([this, alive, generation, ids, error] {
            if (alive.expired() || generation != m_generation) return;
            if (ids.empty()) {
                fireError(error);
                return;
            }
            m_videos = ids;
            startVideo(0);
        });
    });
}

void YouTubeMusicService::startVideo(std::size_t index) {
    m_index = index;
    m_positionMs = 0;
    m_durationMs = 0;
    m_ended = false;
    m_player->load(m_videos[index], m_wantPlay);
    if (!m_wantPlay) setPlaybackState(PlaybackState::Stopped);
}

// ── Transport ─────────────────────────────────────────────────────────────────

void YouTubeMusicService::play() {
    if (!m_player) return;
    m_wantPlay = true;
    m_ended = false;
    // While still searching, the video starts when it is found.
    if (!m_videos.empty()) m_player->play();
    setPlaybackState(PlaybackState::Playing);
}

void YouTubeMusicService::pause() {
    if (!m_player) return;
    m_wantPlay = false;
    if (!m_videos.empty()) m_player->pause();
    setPlaybackState(PlaybackState::Paused);
}

void YouTubeMusicService::stop() {
    if (!m_player) return;
    m_wantPlay = false;
    // Before the state changes below, so the player's "paused" answer is ignored.
    setPlaybackState(PlaybackState::Stopped);
    if (!m_videos.empty()) {
        // Only a started video is rewound: seeking a cued one starts it.
        if (m_positionMs > 0) m_player->seek(0);
        m_player->pause();
    }
    m_positionMs = 0;
    m_ended = false;
}

void YouTubeMusicService::seek(int positionMs) {
    if (!m_player || m_videos.empty()) return;
    m_positionMs = (std::max)(0, positionMs);
    m_ended = false;
    m_player->seek(m_positionMs);
}

int YouTubeMusicService::getPositionMs() const {
    if (m_ended) return m_durationMs;
    // A live stream's position can equal its duration while it goes on.
    return m_durationMs > 0 ? (std::min)(m_positionMs, m_durationMs - 1) : m_positionMs;
}

// ── Player events ─────────────────────────────────────────────────────────────

bool YouTubeMusicService::isCurrent(const std::string& videoId) const {
    return m_index < m_videos.size() && m_videos[m_index] == videoId;
}

// The user can also work the player's own controls, so its state is followed.
void YouTubeMusicService::onPlayerState(const std::string& videoId, int state) {
    if (!isCurrent(videoId)) return;
    switch (state) {
        case SPYouTubePlayer::kPlaying:
            m_wantPlay = true;
            m_ended = false;
            setPlaybackState(PlaybackState::Playing);
            break;
        case SPYouTubePlayer::kPaused:
            if (getPlaybackState() != PlaybackState::Playing) break; // stopped by us
            m_wantPlay = false;
            setPlaybackState(PlaybackState::Paused);
            break;
        case SPYouTubePlayer::kEnded:
            if (m_ended) break;
            m_wantPlay = false;
            m_ended = true;
            m_durationMs = (std::max)(m_durationMs, 1);
            setPlaybackState(PlaybackState::Stopped);
            fireCompleted();
            break;
        default:
            break;
    }
}

void YouTubeMusicService::onPlayerTime(const std::string& videoId, int positionMs, int durationMs) {
    if (!isCurrent(videoId) || m_ended) return;
    m_positionMs = positionMs;
    if (durationMs > 0) m_durationMs = durationMs;
    firePositionChanged(getPositionMs(), m_durationMs);
}

void YouTubeMusicService::onPlayerFailed(const std::string& videoId, int code) {
    if (!isCurrent(videoId)) return;
    if (m_index + 1 < m_videos.size()) {
        startVideo(m_index + 1);
        return;
    }
    m_videos.clear();
    m_wantPlay = false;
    fireError("YouTube can't play this video (error " + std::to_string(code) + ")");
}

} // namespace youtube
} // namespace app
} // namespace space

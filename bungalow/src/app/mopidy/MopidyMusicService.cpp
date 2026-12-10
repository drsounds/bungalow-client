#include "app/mopidy/MopidyMusicService.h"

#include <algorithm>
#include <cctype>
#include <exception>
#include <map>
#include <utility>

namespace space {
namespace app {
namespace mopidy {
namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t kCacheSize = 64;
constexpr std::chrono::seconds kCacheFor{60};

std::string queryFor(const std::string& title, const std::string& artist) {
    return artist.empty() ? title : artist + " " + title;
}

bool isBlank(const std::string& value) {
    return value.find_first_not_of(" \t\r\n") == std::string::npos;
}

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

bool contains(const std::string& haystack, const std::string& needle) {
    return !needle.empty() && lower(haystack).find(lower(needle)) != std::string::npos;
}

/// How well a track fits the wanted title and artist; higher is better.
int score(const Track& track, const std::string& title, const std::string& artist) {
    int points = 0;
    if (lower(track.title) == lower(title)) points += 4;
    else if (contains(track.title, title)) points += 2;
    if (!artist.empty() && contains(track.artist, artist)) points += 3;
    return points;
}

} // namespace

// ── Core ──────────────────────────────────────────────────────────────────────

/// What the background tasks share with the service, so they stay valid when
/// it is gone before they finish.
struct MopidyMusicService::Core {
    explicit Core(Config c) : config(std::move(c)), rpc(config.endpoint, config.transport) {}

    Config config;
    MopidyRpc rpc;

    std::mutex startMutex;
    std::optional<Clock::time_point> lastStart;

    std::mutex cacheMutex;
    std::map<std::string, std::pair<Clock::time_point, std::vector<Track>>> cache;

    nlohmann::json call(const std::string& method, const nlohmann::json& params, bool mayStart) {
        try {
            return rpc.call(method, params);
        } catch (const UnreachableError&) {
            if (!mayStart || !ensureServer()) throw;
        }
        return rpc.call(method, params);
    }

    /// Starts Mopidy when nothing answers, and waits for it.
    bool ensureServer() {
        if (!config.ensureRunning) return false;
        std::lock_guard<std::mutex> lock(startMutex);
        // Another thread may have started it while this one waited.
        try {
            rpc.call("core.get_version");
            return true;
        } catch (const UnreachableError&) {
        } catch (const std::exception&) {
            return true; // it answers, if badly
        }
        const Clock::time_point now = Clock::now();
        if (lastStart && now - *lastStart < kRestartInterval) return false;
        lastStart = now;
        if (!config.ensureRunning()) return false;

        const Clock::time_point deadline = Clock::now() + config.startupTimeout;
        for (;;) {
            try {
                rpc.call("core.get_version");
                return true;
            } catch (const UnreachableError&) {
            } catch (const std::exception&) {
                return true;
            }
            if (Clock::now() >= deadline) return false;
            std::this_thread::sleep_for(std::chrono::milliseconds(250));
        }
    }

    std::vector<Track> search(const std::string& text, bool mayStart) {
        {
            std::lock_guard<std::mutex> lock(cacheMutex);
            const auto found = cache.find(text);
            if (found != cache.end() && Clock::now() - found->second.first < kCacheFor)
                return found->second.second;
        }
        std::vector<Track> tracks = parseSearchResult(
            call("core.library.search", {{"query", {{"any", {text}}}}}, mayStart));
        std::lock_guard<std::mutex> lock(cacheMutex);
        if (cache.size() >= kCacheSize) cache.clear();
        cache[text] = {Clock::now(), tracks};
        return tracks;
    }
};

// ── Construction ──────────────────────────────────────────────────────────────

MopidyMusicService::MopidyMusicService(Config config) : m_config(std::move(config)) {
    if (!m_config.background) m_config.background = service::inlineExecutor();
    if (!m_config.ui) m_config.ui = service::inlineExecutor();
    m_core = std::make_shared<Core>(m_config);
}

MopidyMusicService::~MopidyMusicService() {
    {
        std::lock_guard<std::mutex> lock(m_pollMutex);
        m_pollQuit = true;
    }
    m_pollWake.notify_all();
    if (m_pollThread.joinable()) m_pollThread.join();
}

// ── Resolution ────────────────────────────────────────────────────────────────

std::optional<service::MusicService::Candidate> MopidyMusicService::lookup(const std::string&) {
    return std::nullopt;
}

std::vector<Track> MopidyMusicService::search(const std::string& text, bool mayStart) {
    if (isBlank(text)) return {};
    return m_core->search(text, mayStart);
}

std::optional<service::MusicService::Candidate> MopidyMusicService::lookupByTitleArtist(
    const std::string& title, const std::string& artist) {
    if (isBlank(title)) return std::nullopt;
    const std::vector<Track> tracks = search(title, false);
    const Track* best = nullptr;
    int bestScore = -1;
    for (const Track& track : tracks) {
        const int points = score(track, title, artist);
        if (points > bestScore) { best = &track; bestScore = points; }
    }
    // Hits matching neither the title nor the artist are just noise.
    if (!best || bestScore <= 0) return std::nullopt;
    return Candidate{kUriPrefix + best->uri, best->title, best->artist, false};
}

std::vector<service::MusicService::Candidate> MopidyMusicService::findCandidates(
    const std::string&, const std::string& title, const std::string& artist) {
    std::vector<Candidate> candidates;
    if (isBlank(title)) return candidates;
    std::vector<Track> tracks = m_core->search(title, true);
    std::stable_sort(tracks.begin(), tracks.end(), [&](const Track& a, const Track& b) {
        return score(a, title, artist) > score(b, title, artist);
    });
    for (const Track& track : tracks) {
        if (candidates.size() >= kChooserLimit) break;
        if (score(track, title, artist) <= 0) continue;
        candidates.push_back(Candidate{kUriPrefix + track.uri, track.title, track.artist, false});
    }
    return candidates;
}

// ── Loading ───────────────────────────────────────────────────────────────────

bool MopidyMusicService::acceptsUri(const std::string& uri) const {
    return uri.size() > kUriPrefix.size() && uri.compare(0, kUriPrefix.size(), kUriPrefix) == 0;
}

bool MopidyMusicService::beginLoad() {
    ++m_generation;
    // Silences the previous track while the next one is found.
    if (m_loaded) command("core.playback.stop");
    m_loaded = false;
    m_tlid = -1;
    m_wantPlay = false;
    m_started = false;
    m_sawPlaying = false;
    m_ended = false;
    m_positionMs = 0;
    m_durationMs = 0;
    m_failedPolls = 0;
    m_positionAt = Clock::now();
    setPolling(false);
    setPlaybackState(PlaybackState::Loading);
    return true;
}

void MopidyMusicService::loadUri(const std::string& uri) {
    if (!acceptsUri(uri)) {
        fireError("Not a Mopidy track: " + uri);
        return;
    }
    const std::string wanted = uri.substr(kUriPrefix.size());
    beginLoad();
    load([wanted](Core&) { return wanted; });
}

void MopidyMusicService::loadByTitleArtist(const std::string& title, const std::string& artist) {
    beginLoad();
    load([title, artist](Core& core) {
        std::vector<Track> tracks = core.search(title, true);
        const Track* best = nullptr;
        int bestScore = -1;
        for (const Track& track : tracks) {
            const int points = score(track, title, artist);
            if (points > bestScore) { best = &track; bestScore = points; }
        }
        if (!best || bestScore <= 0) throw std::runtime_error("Couldn't find \"" + title + "\" on Mopidy");
        return best->uri;
    });
}

void MopidyMusicService::load(std::function<std::string(Core&)> pick) {
    const std::uint64_t generation = m_generation;
    const std::weak_ptr<bool> alive = m_alive;
    const service::Executor ui = m_config.ui;
    const std::shared_ptr<Core> core = m_core;
    m_config.background([this, core, alive, ui, pick, generation] {
        long long tlid = -1;
        Track track;
        std::string error;
        try {
            const std::string uri = pick(*core);
            core->call("core.tracklist.clear", nullptr, true);
            const nlohmann::json added = core->call("core.tracklist.add", {{"uris", {uri}}}, true);
            tlid = firstTlid(added);
            const std::vector<Track> tracks = parseTlTracks(added);
            if (tlid < 0 || tracks.empty()) error = "Mopidy can't play " + uri;
            else track = tracks.front();
        } catch (const std::exception& e) {
            error = e.what();
        }
        ui([this, alive, generation, tlid, track, error] {
            if (alive.expired() || generation != m_generation) return;
            if (!error.empty()) onFailed(generation, error);
            else onLoaded(generation, tlid, track);
        });
    });
}

void MopidyMusicService::onLoaded(std::uint64_t, long long tlid, const Track& track) {
    m_loaded = true;
    m_tlid = tlid;
    m_durationMs = track.lengthMs;
    fireTrackChanged(track.title, track.artist, track.album);
    startPolling();
    if (m_wantPlay) sendPlay();
    else setPlaybackState(PlaybackState::Stopped);
}

void MopidyMusicService::onFailed(std::uint64_t, const std::string& message) {
    m_wantPlay = false;
    setPolling(false);
    fireError(message);
}

// ── Transport ─────────────────────────────────────────────────────────────────

void MopidyMusicService::command(const std::string& method, nlohmann::json params) {
    const std::uint64_t generation = m_generation;
    const std::weak_ptr<bool> alive = m_alive;
    const service::Executor ui = m_config.ui;
    const std::shared_ptr<Core> core = m_core;
    ++m_pendingCommands;
    m_config.background([this, core, alive, ui, method, params, generation] {
        std::string message;
        try {
            core->call(method, params, true);
        } catch (const std::exception& e) {
            message = e.what();
        }
        const Clock::time_point doneAt = Clock::now();
        ui([this, alive, generation, message, doneAt] {
            if (alive.expired()) return;
            --m_pendingCommands;
            m_commandsDoneAt = doneAt;
            if (!message.empty() && generation == m_generation) onFailed(generation, message);
        });
    });
}

void MopidyMusicService::sendPlay() {
    m_ended = false;
    m_playSentAt = Clock::now();
    // A paused track is resumed; anything else begins.
    if (m_started) command("core.playback.resume");
    else command("core.playback.play", {{"tlid", m_tlid}});
    m_started = true;
    setPolling(true);
    setPlaybackState(PlaybackState::Playing);
}

void MopidyMusicService::play() {
    // Nothing is being loaded: there is no track, or it couldn't be loaded.
    if (!m_loaded && getPlaybackState() != PlaybackState::Loading) return;
    m_wantPlay = true;
    // While still being found, the track starts when it is loaded.
    if (m_loaded) sendPlay();
    else setPlaybackState(PlaybackState::Playing);
}

void MopidyMusicService::pause() {
    if (!m_loaded && getPlaybackState() != PlaybackState::Loading) return;
    m_wantPlay = false;
    if (m_loaded) {
        m_positionMs = getPositionMs();
        m_positionAt = Clock::now();
        command("core.playback.pause");
    }
    setPlaybackState(PlaybackState::Paused);
}

void MopidyMusicService::stop() {
    m_wantPlay = false;
    if (m_loaded) command("core.playback.stop");
    m_started = false;
    m_sawPlaying = false;
    m_ended = false;
    m_positionMs = 0;
    m_positionAt = Clock::now();
    setPlaybackState(PlaybackState::Stopped);
}

void MopidyMusicService::seek(int positionMs) {
    if (!m_loaded || !m_started) return;
    m_positionMs = (std::max)(0, positionMs);
    m_positionAt = Clock::now();
    m_ended = false;
    command("core.playback.seek", {{"time_position", m_positionMs}});
}

int MopidyMusicService::getPositionMs() const {
    if (m_ended) return m_durationMs;
    int position = m_positionMs;
    if (getPlaybackState() == PlaybackState::Playing && m_sawPlaying)
        position += static_cast<int>(
            std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - m_positionAt).count());
    return m_durationMs > 0 ? (std::min)(position, m_durationMs - 1) : position;
}

// ── Following Mopidy ──────────────────────────────────────────────────────────

void MopidyMusicService::onPolled(std::uint64_t generation, Clock::time_point askedAt, bool ok,
                                  const std::string& state, int positionMs) {
    if (generation != m_generation || !m_loaded) return;
    if (!ok) {
        // Mopidy has gone away.
        if (++m_failedPolls >= 3 && m_wantPlay) {
            m_wantPlay = false;
            m_started = false;
            setPolling(false);
            fireError("Lost the connection to Mopidy");
        }
        return;
    }
    m_failedPolls = 0;
    // An answer to a question asked before Mopidy got to our latest command says nothing new.
    if (m_pendingCommands > 0 || askedAt < m_commandsDoneAt) return;

    const PlaybackState ours = getPlaybackState();
    if (state == "playing") {
        m_sawPlaying = true;
        m_positionMs = positionMs;
        m_positionAt = Clock::now();
        if (ours == PlaybackState::Playing) firePositionChanged(getPositionMs(), m_durationMs);
    } else if (state == "paused") {
        // Paused from another Mopidy client.
        if (ours == PlaybackState::Playing && m_sawPlaying) {
            m_wantPlay = false;
            m_positionMs = positionMs;
            m_positionAt = Clock::now();
            setPlaybackState(PlaybackState::Paused);
        }
    } else if (state == "stopped") {
        if (ours != PlaybackState::Playing || m_ended) return;
        const auto sinceStart = std::chrono::duration_cast<std::chrono::milliseconds>(Clock::now() - m_playSentAt);
        if (m_sawPlaying || (m_durationMs > 0 && sinceStart > std::chrono::milliseconds(m_durationMs) + m_config.pollInterval)) {
            // Mopidy ran out of track (a short one may have ended between two polls).
            m_wantPlay = false;
            m_started = false;
            m_ended = true;
            m_durationMs = (std::max)(m_durationMs, 1);
            setPolling(false);
            setPlaybackState(PlaybackState::Stopped);
            fireCompleted();
        } else if (sinceStart > m_config.startTimeout) {
            m_started = false;
            onFailed(generation, "Mopidy did not start playing the track");
        }
    }
}

void MopidyMusicService::startPolling() {
    if (m_pollThread.joinable()) return;
    m_pollThread = std::thread([this] { pollLoop(); });
}

void MopidyMusicService::setPolling(bool active) {
    {
        std::lock_guard<std::mutex> lock(m_pollMutex);
        m_pollActive = active;
        m_pollGeneration = m_generation;
    }
    m_pollWake.notify_all();
}

void MopidyMusicService::pollLoop() {
    const std::shared_ptr<Core> core = m_core;
    const service::Executor ui = m_config.ui;
    const std::weak_ptr<bool> alive = m_alive;
    std::unique_lock<std::mutex> lock(m_pollMutex);
    for (;;) {
        m_pollWake.wait(lock, [this] { return m_pollQuit || m_pollActive; });
        if (m_pollQuit) return;
        const std::uint64_t generation = m_pollGeneration;
        lock.unlock();

        const Clock::time_point askedAt = Clock::now();
        bool ok = true;
        std::string state;
        int position = 0;
        try {
            state = core->call("core.playback.get_state", nullptr, false).get<std::string>();
            const nlohmann::json time = core->call("core.playback.get_time_position", nullptr, false);
            position = time.is_number() ? time.get<int>() : 0;
        } catch (const std::exception&) {
            ok = false;
        }
        ui([this, alive, generation, askedAt, ok, state, position] {
            if (alive.expired()) return;
            onPolled(generation, askedAt, ok, state, position);
        });

        lock.lock();
        m_pollWake.wait_for(lock, core->config.pollInterval, [this] { return m_pollQuit || !m_pollActive; });
        if (m_pollQuit) return;
    }
}

} // namespace mopidy
} // namespace app
} // namespace space

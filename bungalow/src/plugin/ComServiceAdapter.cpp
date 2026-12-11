#include "plugin/ComServiceAdapter.h"

#include "service/MediaService.h"
#include "service/MusicCatalogueService.h"
#include "service/MusicService.h"
#include "service/PlaylistService.h"
#include "playlist/PlaylistPolicy.h"

#include <nlohmann/json.hpp>

#include <atomic>
#include <functional>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <vector>

namespace space {
namespace plugin {

using namespace com;
using service::Executor;

SPSession toSession(ISession* session, const std::string& serviceId) {
    if (!session) return {};
    SPUser user;
    user.id = getString([&](IString** o) { return session->GetUserId(o); });
    user.name = getString([&](IString** o) { return session->GetUserDisplayName(o); });
    if (!user.isValid()) return {};

    SPSession result(std::move(user), serviceId);
    ComPtr<IString> data;
    if (session->GetData(data.put()) == kOk && data) {
        const std::string text = toStd(data.get());
        nlohmann::json parsed = nlohmann::json::parse(text, nullptr, false);
        // Not JSON after all: keep it, as a JSON string.
        result.setData(parsed.is_discarded() ? nlohmann::json(text) : parsed);
    }
    return result;
}

namespace {

std::string orEmpty(const char* s) { return s ? s : ""; }

// ── Sign-in callback handed to the plugin ────────────────────────────────────

class LoginCallback final : public ComObject<ILoginCallback> {
public:
    LoginCallback(Executor ui, std::string serviceId, std::function<void(const SPSession&)> onSuccess,
                  std::function<void(const std::string&)> onError)
        : m_ui(std::move(ui)), m_serviceId(std::move(serviceId)), m_onSuccess(std::move(onSuccess)),
          m_onError(std::move(onError)) {}

    Result BUNGALOW_CALL OnSuccess(ISession* session) override {
        // Copied (and encrypted) here: `session` is only valid for this call.
        SPSession converted = toSession(session, m_serviceId);
        if (!converted.isValid()) return fail("The service returned an invalid session") ? kInvalidArg : kFail;
        if (m_done.exchange(true)) return kFail;
        m_ui([onSuccess = std::move(m_onSuccess), converted] {
            if (onSuccess) onSuccess(converted);
        });
        return kOk;
    }

    Result BUNGALOW_CALL OnError(const char* message) override {
        return fail(orEmpty(message)) ? kOk : kFail;
    }

    /// Reports a failure unless an outcome was already reported.
    bool fail(std::string message) {
        if (m_done.exchange(true)) return false;
        m_ui([onError = std::move(m_onError), message = std::move(message)] {
            if (onError) onError(message);
        });
        return true;
    }

private:
    Executor                               m_ui;
    std::string                            m_serviceId;
    std::function<void(const SPSession&)>  m_onSuccess;
    std::function<void(const std::string&)> m_onError;
    std::atomic<bool>                      m_done{false};
};

// ── Playback listener handed to the plugin ───────────────────────────────────

/// Where a HostPlaybackListener delivers, on the UI thread.
struct PlaybackSink {
    virtual void deliverState(int32_t state) = 0;
    virtual void deliverPosition(int32_t positionMs, int32_t durationMs) = 0;
    virtual void deliverTrack(const std::string& title, const std::string& artist, const std::string& album) = 0;
    virtual void deliverError(const std::string& message) = 0;
    virtual void deliverCompleted() = 0;

protected:
    ~PlaybackSink() = default;
};

class HostPlaybackListener final : public ComObject<IPlaybackListener> {
public:
    HostPlaybackListener(Executor ui, PlaybackSink* sink) : m_ui(std::move(ui)), m_sink(sink) {}

    /// UI thread. Events still queued, or raised later, are dropped.
    void detach() { m_sink = nullptr; }

    Result BUNGALOW_CALL OnStateChanged(int32_t state) override {
        return post([state](PlaybackSink& s) { s.deliverState(state); });
    }
    Result BUNGALOW_CALL OnPositionChanged(int32_t positionMs, int32_t durationMs) override {
        return post([positionMs, durationMs](PlaybackSink& s) { s.deliverPosition(positionMs, durationMs); });
    }
    Result BUNGALOW_CALL OnTrackChanged(const char* title, const char* artist, const char* album) override {
        return post([t = orEmpty(title), a = orEmpty(artist), al = orEmpty(album)](PlaybackSink& s) {
            s.deliverTrack(t, a, al);
        });
    }
    Result BUNGALOW_CALL OnError(const char* message) override {
        return post([m = orEmpty(message)](PlaybackSink& s) { s.deliverError(m); });
    }
    Result BUNGALOW_CALL OnCompleted() override {
        return post([](PlaybackSink& s) { s.deliverCompleted(); });
    }

private:
    template <class Fn> Result post(Fn fn) {
        // The task keeps the listener alive; m_sink is only read on the UI thread.
        m_ui([self = ComPtr<HostPlaybackListener>(this), fn = std::move(fn)] {
            if (self->m_sink) fn(*self->m_sink);
        });
        return kOk;
    }

    Executor      m_ui;
    PlaybackSink* m_sink;
};

// ── Catalogue results handed to the plugin ───────────────────────────────────

class HostCatalogueResults final : public ComObject<ICatalogueResults> {
public:
    using Catalogue = service::MusicCatalogueService;

    struct Found {
        std::vector<Catalogue::Artist>    artists;
        std::vector<Catalogue::Release>   releases;
        std::vector<Catalogue::Recording> recordings;
        std::string                       error;
    };

    Result BUNGALOW_CALL AddArtist(const char* id, const char* isni, const char* name) override {
        return add([&](Found& f) { f.artists.push_back({orEmpty(id), orEmpty(isni), orEmpty(name)}); });
    }
    Result BUNGALOW_CALL AddRelease(const char* id, const char* upc, const char* title, const char* artist,
                                    const char* releaseDate, const char* coverArtUri) override {
        return add([&](Found& f) {
            f.releases.push_back({orEmpty(id), orEmpty(upc), orEmpty(title), orEmpty(artist),
                                  orEmpty(releaseDate), orEmpty(coverArtUri)});
        });
    }
    Result BUNGALOW_CALL AddRecording(const char* id, const char* isrc, const char* title, const char* artist,
                                      int32_t durationMs, const char* const* credits,
                                      uint32_t creditCount) override {
        if (!credits && creditCount) return kPointer;
        return add([&](Found& f) {
            Catalogue::Recording recording{orEmpty(id), orEmpty(isrc), orEmpty(title), orEmpty(artist),
                                           durationMs > 0 ? durationMs : 0, {}};
            for (uint32_t i = 0; i < creditCount; ++i)
                if (credits[i] && *credits[i]) recording.artists.emplace_back(credits[i]);
            f.recordings.push_back(std::move(recording));
        });
    }
    Result BUNGALOW_CALL SetError(const char* message) override {
        return add([&](Found& f) { f.error = orEmpty(message); });
    }

    /// The call returned: what was added, and no more is taken.
    Found take() {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_closed = true;
        return std::move(m_found);
    }

private:
    template <class Fn> Result add(Fn fn) {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (m_closed) return kFail;
        fn(m_found);
        return kOk;
    }

    std::mutex m_mutex;
    Found      m_found;
    bool       m_closed = false;
};

// ── The adapters ─────────────────────────────────────────────────────────────

struct Core {
    ComPtr<IService>      service;
    ComPtr<IAuthAspect>   auth;
    ComPtr<IMediaService> media;
    ComPtr<IMusicService> music;
    ComPtr<ICatalogueService> catalogue;
    ComPtr<IPlaylistService> playlists;
    Executor              ui;
    std::string           id;
    std::string           name;
};

/// Identity, lifecycle and sign-in. Base is Service, MediaService or MusicService.
template <class Base> class ComServiceImpl : public Base {
public:
    explicit ComServiceImpl(Core core) : m(std::move(core)) {}

    std::string getId() const override { return m.id; }
    std::string getName() const override { return m.name; }
    std::string getIconPath() const override {
        return getString([&](IString** o) { return m.service->GetIconPath(o); });
    }

    void onCreate() override { m.service->OnCreate(); }
    void onStart() override { m.service->OnStart(); }
    void onStop() override { m.service->OnStop(); }
    void onDestroy() override { m.service->OnDestroy(); }

    bool supportsLogin() const override {
        int32_t value = 0;
        return m.auth && succeeded(m.auth->SupportsLogin(&value)) && value != 0;
    }

    void login(std::function<void(const SPSession&)> onSuccess,
               std::function<void(const std::string&)> onError) override {
        auto callback = make<LoginCallback>(m.ui, m.id, std::move(onSuccess), std::move(onError));
        if (!m.auth) {
            callback->fail("This service has no sign-in");
        } else if (failed(m.auth->Login(callback.get()))) {
            callback->fail("The sign-in could not be started");
        }
    }

    void logout() override {
        if (m.auth) m.auth->Logout();
    }

    bool isLoggedIn() const override {
        int32_t value = 0;
        return m.auth && succeeded(m.auth->IsLoggedIn(&value)) && value != 0;
    }

    SPSession getSession() const override {
        ComPtr<ISession> session;
        if (!m.auth || m.auth->GetSession(session.put()) != kOk) return {};
        return toSession(session.get(), m.id);
    }

protected:
    Core m;
};

using PlaybackState = service::MediaService::PlaybackState;

/// Adds transport control and playback events. Base is MediaService or MusicService.
template <class Base> class ComMediaImpl : public ComServiceImpl<Base>, private PlaybackSink {
public:
    explicit ComMediaImpl(Core core) : ComServiceImpl<Base>(std::move(core)) {
        m_listener = make<HostPlaybackListener>(this->m.ui, static_cast<PlaybackSink*>(this));
        this->m.media->SetPlaybackListener(m_listener.get());
    }
    ~ComMediaImpl() override { detachListener(); }

    void onDestroy() override {
        detachListener(); // before the service tears itself down
        ComServiceImpl<Base>::onDestroy();
    }

    bool acceptsUri(const std::string& uri) const override {
        int32_t value = 0;
        return succeeded(this->m.media->AcceptsUri(uri.c_str(), &value)) && value != 0;
    }
    void loadUri(const std::string& uri) override {
        if (failed(this->m.media->LoadUri(uri.c_str()))) this->fireError("The service could not load " + uri);
    }
    void play() override { this->m.media->Play(); }
    void pause() override { this->m.media->Pause(); }
    void stop() override { this->m.media->Stop(); }
    void seek(int positionMs) override { this->m.media->Seek(positionMs); }

    int getPositionMs() const override {
        int32_t value = 0;
        return succeeded(this->m.media->GetPositionMs(&value)) ? value : 0;
    }
    int getDurationMs() const override {
        int32_t value = 0;
        return succeeded(this->m.media->GetDurationMs(&value)) ? value : 0;
    }

private:
    void detachListener() {
        if (!m_listener) return;
        this->m.media->SetPlaybackListener(nullptr);
        m_listener->detach();
        m_listener.reset();
    }

    void deliverState(int32_t state) override {
        if (state < kPlaybackIdle || state > kPlaybackError) return;
        this->setPlaybackState(static_cast<PlaybackState>(state));
    }
    void deliverPosition(int32_t positionMs, int32_t durationMs) override {
        this->firePositionChanged(positionMs, durationMs);
    }
    void deliverTrack(const std::string& title, const std::string& artist, const std::string& album) override {
        this->fireTrackChanged(title, artist, album);
    }
    void deliverError(const std::string& message) override { this->fireError(message); }
    void deliverCompleted() override { this->fireCompleted(); }

    ComPtr<HostPlaybackListener> m_listener;
};

class ComMusicService : public ComMediaImpl<service::MusicService> {
public:
    using ComMediaImpl<service::MusicService>::ComMediaImpl;

    std::optional<Candidate> lookup(const std::string& isrc) override {
        ComPtr<IString> uri, title, artist;
        const Result r = m.music->Lookup(isrc.c_str(), uri.put(), title.put(), artist.put());
        return candidate(r, uri, title, artist, true);
    }

    std::optional<Candidate> lookupByTitleArtist(const std::string& title, const std::string& artist) override {
        ComPtr<IString> uri, foundTitle, foundArtist;
        const Result r = m.music->LookupByTitleArtist(title.c_str(), artist.c_str(), uri.put(),
                                                      foundTitle.put(), foundArtist.put());
        return candidate(r, uri, foundTitle, foundArtist, false);
    }

private:
    static std::optional<Candidate> candidate(Result r, const ComPtr<IString>& uri, const ComPtr<IString>& title,
                                              const ComPtr<IString>& artist, bool byIsrc) {
        if (r != kOk) return std::nullopt;
        Candidate c;
        c.uri = toStd(uri.get());
        c.title = toStd(title.get());
        c.artist = toStd(artist.get());
        c.byIsrc = byIsrc;
        return c;
    }
};

/// A service with no other capability. Its Service base is virtual, so a
/// catalogue added to it shares it.
class PlainService : public virtual service::Service {};

/// Adds the catalogue capability to the adapter Impl.
template <class Impl> class WithCatalogue : public Impl, public service::MusicCatalogueService {
public:
    explicit WithCatalogue(Core core) : Impl(std::move(core)) {}

    std::vector<Artist> searchArtists(const std::string& query) override {
        return ask([&](ICatalogueService& c, ICatalogueResults* r) { return c.SearchArtists(query.c_str(), r); })
            .artists;
    }
    std::vector<Release> searchReleases(const std::string& query) override {
        return ask([&](ICatalogueService& c, ICatalogueResults* r) { return c.SearchReleases(query.c_str(), r); })
            .releases;
    }
    std::vector<Recording> searchRecordings(const std::string& query) override {
        return ask([&](ICatalogueService& c, ICatalogueResults* r) { return c.SearchRecordings(query.c_str(), r); })
            .recordings;
    }

    std::optional<Artist> getArtistByIsni(const std::string& isni) override {
        return first(ask([&](ICatalogueService& c, ICatalogueResults* r) {
            return c.LookupArtistByIsni(isni.c_str(), r);
        }).artists);
    }
    std::optional<Release> getReleaseByUpc(const std::string& upc) override {
        return first(ask([&](ICatalogueService& c, ICatalogueResults* r) {
            return c.LookupReleaseByUpc(upc.c_str(), r);
        }).releases);
    }
    std::optional<Recording> getRecordingByIsrc(const std::string& isrc) override {
        return first(ask([&](ICatalogueService& c, ICatalogueResults* r) {
            return c.LookupRecordingByIsrc(isrc.c_str(), r);
        }).recordings);
    }

    std::vector<Release> browseReleasesByArtist(const std::string& artistId, int offset, int limit) override {
        return ask([&](ICatalogueService& c, ICatalogueResults* r) {
            return c.BrowseReleasesByArtist(artistId.c_str(), offset, limit, r);
        }).releases;
    }
    std::vector<Recording> browseRecordingsByRelease(const std::string& releaseId, int offset,
                                                     int limit) override {
        return ask([&](ICatalogueService& c, ICatalogueResults* r) {
            return c.BrowseRecordingsByRelease(releaseId.c_str(), offset, limit, r);
        }).recordings;
    }

private:
    /// Runs one catalogue call, throwing std::runtime_error when it fails.
    template <class Call> HostCatalogueResults::Found ask(Call call) {
        auto sink = make<HostCatalogueResults>();
        const Result result = call(*this->m.catalogue.get(), sink.get());
        HostCatalogueResults::Found found = sink->take();
        if (result == kNotImpl) return {};
        if (failed(result))
            throw std::runtime_error(found.error.empty() ? this->m.name + " couldn't be asked" : found.error);
        return found;
    }

    template <class Entity> static std::optional<Entity> first(std::vector<Entity> entities) {
        if (entities.empty()) return std::nullopt;
        return std::move(entities.front());
    }
};

/// Adds the playlist capability to the adapter Impl. The documents cross as
/// JSON (see IPlaylistService); a failed call throws std::runtime_error with
/// the plugin's message.
template <class Impl> class WithPlaylists : public Impl, public service::PlaylistService {
public:
    explicit WithPlaylists(Core core) : Impl(std::move(core)) {}

    int matchUri(const std::string& uri) const override {
        int32_t score = 0;
        return succeeded(playlists().MatchUri(uri.c_str(), &score)) && score > 0 ? score : 0;
    }

    Features getFeatures() const override {
        uint32_t flags = 0;
        if (failed(playlists().GetFeatures(&flags))) return 0;
        Features features = 0;
        if (flags & kPlaylistCreates) features |= CreatesPlaylists;
        if (flags & kPlaylistVersioned) features |= Versioned;
        if (flags & kPlaylistForks) features |= Forks;
        if (flags & kPlaylistMergeRequests) features |= MergeRequests;
        return features;
    }

    std::vector<Playlist> getPlaylists() override {
        const auto json = text("list its playlists", optional, [&](IString** o, IString** e) {
            return playlists().GetPlaylists(o, e);
        });
        std::vector<Playlist> out;
        if (!json) return out;
        return read("playlists", [&] {
            const auto parsed = nlohmann::json::parse(*json);
            if (!parsed.is_array()) throw std::invalid_argument("not an array");
            for (const auto& entry : parsed) {
                out.push_back(playlist::playlistFromJson(entry));
                playlist::policy::sanitize(out.back());
            }
            return out;
        });
    }

    std::optional<Playlist> getPlaylist(const std::string& uri) override {
        const auto json = text("open the playlist", required, [&](IString** o, IString** e) {
            return playlists().GetPlaylist(uri.c_str(), o, e);
        });
        if (!json) return std::nullopt;
        return read("a playlist", [&] {
            Playlist found = playlist::playlistFromJson(nlohmann::json::parse(*json));
            if (found.uri.empty()) found.uri = uri;
            playlist::policy::sanitize(found);
            return std::optional<Playlist>(std::move(found));
        });
    }

    Permissions getPermissions(const std::string& uri) const override {
        uint32_t flags = 0;
        if (failed(playlists().GetPermissions(uri.c_str(), &flags))) return Read;
        Permissions permissions = 0;
        if (flags & kPlaylistRead) permissions |= Read;
        if (flags & kPlaylistWrite) permissions |= Write;
        if (flags & kPlaylistDelete) permissions |= Delete;
        if (flags & kPlaylistShare) permissions |= Share;
        if (flags & kPlaylistFork) permissions |= Fork;
        return permissions;
    }

    std::string createPlaylist(const std::string& name) override {
        playlist::policy::checkName(name);
        return text("create playlists", required, [&](IString** o, IString** e) {
            return playlists().CreatePlaylist(name.c_str(), o, e);
        }).value_or(std::string());
    }

    void deletePlaylist(const std::string& uri) override {
        text("delete playlists", required, [&](IString**, IString** e) {
            return playlists().DeletePlaylist(uri.c_str(), e);
        });
    }

    std::string applyChanges(const std::string& uri, const std::vector<PlaylistChange>& changes,
                             const std::string& message) override {
        playlist::policy::checkChanges(changes, message);
        const std::string json = playlist::toJson(changes).dump();
        return text("change playlists", required, [&](IString** o, IString** e) {
            return playlists().ApplyChanges(uri.c_str(), json.c_str(), message.c_str(), o, e);
        }).value_or(std::string());
    }

    std::string getHead(const std::string& uri) override {
        return text("tell the revision", optional, [&](IString** o, IString** e) {
            return playlists().GetHead(uri.c_str(), o, e);
        }).value_or(std::string());
    }

    std::vector<PlaylistRevision> getRevisions(const std::string& uri, const std::string& since,
                                               int limit) override {
        const auto json = text("tell the history", optional, [&](IString** o, IString** e) {
            return playlists().GetRevisions(uri.c_str(), since.c_str(), limit, o, e);
        });
        if (!json) return {};
        return read("revisions", [&] { return playlist::revisionsFromJson(nlohmann::json::parse(*json)); });
    }

    std::optional<Playlist> getSnapshot(const std::string& uri, const std::string& revision) override {
        bool unsupported = false;
        const auto json = text("show earlier revisions", optional, [&](IString** o, IString** e) {
            return playlists().GetSnapshot(uri.c_str(), revision.c_str(), o, e);
        }, &unsupported);
        if (unsupported) return PlaylistService::getSnapshot(uri, revision);
        if (!json) return std::nullopt;
        return read("a playlist", [&] {
            Playlist found = playlist::playlistFromJson(nlohmann::json::parse(*json));
            if (found.uri.empty()) found.uri = uri;
            playlist::policy::sanitize(found);
            return std::optional<Playlist>(std::move(found));
        });
    }

    std::string receiveRevisions(const std::string& uri, const std::vector<PlaylistRevision>& revisions) override {
        for (const auto& revision : revisions) playlist::policy::checkChanges(revision.changes, revision.message);
        const std::string json = playlist::toJson(revisions).dump();
        return text("take revisions", required, [&](IString** o, IString** e) {
            return playlists().ReceiveRevisions(uri.c_str(), json.c_str(), o, e);
        }).value_or(std::string());
    }

    bool sync(const std::string& uri) override {
        int32_t changed = 0;
        text("sync", optional, [&](IString**, IString** e) { return playlists().Sync(uri.c_str(), &changed, e); });
        return changed != 0;
    }

    std::string forkPlaylist(const std::string& uri) override {
        return text("fork playlists", required, [&](IString** o, IString** e) {
            return playlists().Fork(uri.c_str(), o, e);
        }).value_or(std::string());
    }

    std::string requestMerge(const std::string& uri, const std::string& title, const std::string& body) override {
        return text("propose changes to other playlists", required, [&](IString** o, IString** e) {
            return playlists().RequestMerge(uri.c_str(), title.c_str(), body.c_str(), o, e);
        }).value_or(std::string());
    }

private:
    /// What kNotImpl means: "can't" (an error), or nothing.
    enum Unsupported { required, optional };

    IPlaylistService& playlists() const { return *this->m.playlists.get(); }

    /// Runs one call with a string out parameter (and an error one), throwing
    /// std::runtime_error when it fails. nullopt when it returns kFalse, or
    /// kNotImpl where that is allowed (then *notImplemented is set).
    template <class Call>
    std::optional<std::string> text(const char* what, Unsupported unsupported, Call call,
                                    bool* notImplemented = nullptr) {
        ComPtr<IString> out, error;
        const Result result = call(out.put(), error.put());
        if (result == kNotImpl) {
            if (unsupported == required) throw std::runtime_error(this->m.name + " can't " + what);
            if (notImplemented) *notImplemented = true;
            return std::nullopt;
        }
        if (failed(result)) {
            const std::string message = toStd(error.get());
            throw std::runtime_error(message.empty() ? this->m.name + " couldn't " + what : message);
        }
        if (result == kFalse || !out) return std::nullopt;
        return toStd(out.get());
    }

    /// Converts what the plugin returned, which may be malformed.
    template <class Convert> auto read(const char* what, Convert convert) -> decltype(convert()) {
        try {
            return convert();
        } catch (const std::exception& e) {
            throw std::runtime_error(this->m.name + " returned " + what + " that could not be read: " + e.what());
        }
    }
};

/// Impl, as a catalogue and as a playlist service too when the plugin's
/// service is one.
template <class Impl> std::unique_ptr<service::Service> adapt(Core core) {
    const bool catalogue = static_cast<bool>(core.catalogue);
    const bool playlists = static_cast<bool>(core.playlists);
    if (catalogue && playlists) return std::make_unique<WithPlaylists<WithCatalogue<Impl>>>(std::move(core));
    if (catalogue) return std::make_unique<WithCatalogue<Impl>>(std::move(core));
    if (playlists) return std::make_unique<WithPlaylists<Impl>>(std::move(core));
    return std::make_unique<Impl>(std::move(core));
}

} // namespace

std::unique_ptr<service::Service> wrapService(ComPtr<IService> svc, Executor ui) {
    if (!svc) return nullptr;
    Core core;
    core.id = getString([&](IString** o) { return svc->GetId(o); });
    if (core.id.empty()) return nullptr;
    core.name = getString([&](IString** o) { return svc->GetName(o); });
    if (core.name.empty()) core.name = core.id;
    core.auth = svc.as<IAuthAspect>();
    core.media = svc.as<IMediaService>();
    core.music = svc.as<IMusicService>();
    core.catalogue = svc.as<ICatalogueService>();
    core.playlists = svc.as<IPlaylistService>();
    core.ui = std::move(ui);
    core.service = std::move(svc);

    if (core.media && core.music) return adapt<ComMusicService>(std::move(core));
    if (core.media) return adapt<ComMediaImpl<service::MediaService>>(std::move(core));
    return adapt<ComServiceImpl<PlainService>>(std::move(core));
}

} // namespace plugin
} // namespace space

#include "plugin/PythonHost.h"

#ifndef BUNGALOW_PYTHON

// ── Built without Python ─────────────────────────────────────────────────────

namespace space {
namespace plugin {

struct PythonHost::Impl {};

bool PythonHost::available() { return false; }

std::unique_ptr<PythonHost> PythonHost::create(const std::filesystem::path&, std::string* error) {
    if (error) *error = "This build of Bungalow has no Python support";
    return nullptr;
}

PythonHost::PythonHost(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
PythonHost::~PythonHost() = default;

int PythonHost::loadDirectory(const std::filesystem::path&, PluginManager&, PluginSource) { return 0; }

bool PythonHost::loadFile(const std::filesystem::path&, PluginManager&, PluginSource, std::string* error) {
    if (error) *error = "This build of Bungalow has no Python support";
    return false;
}

} // namespace plugin
} // namespace space

#else

// ── Embedded Python ──────────────────────────────────────────────────────────
//
// A Python plugin is turned into the same COM objects a C++ plugin provides:
// PyApplication (com::IApplication) around its module, PyService
// (com::IService + capabilities) around each bungalow.Service it registers.
// From there the PluginManager and the adapters treat it like any other.
//
// The Python side of the API (the `bungalow` module) is the source in
// kBungalowModule; it does the marshalling, so the C++ side only exchanges
// strings, numbers and tuples with the `_host_*` methods of bungalow.Service.
// The native bits it needs (reporting a sign-in, playback events, registering
// a service) are in the `_bungalow` module.
//
// The GIL is released while the host runs; every entry into Python takes it.

#include "plugin/PluginSupport.h"

#include <pybind11/embed.h>
#include <pybind11/stl.h>

#include <algorithm>
#include <cctype>
#include <iostream>
#include <mutex>
#include <optional>

namespace py = pybind11;

namespace space {
namespace plugin {

using namespace com;
namespace fs = std::filesystem;

namespace {

const char* const kBungalowModule = R"PY(
"""The Bungalow plugin API. See docs/docs/architecture/plugins.md."""
import importlib.util as _util
import json as _json
import os as _os
import sys as _sys

# Playback states, for Service.playback.state().
IDLE, LOADING, PLAYING, PAUSED, STOPPED, ERROR = range(6)


class Session:
    """A sign-in: who is signed in, plus what is needed to resume it.

    `data` is anything json.dumps accepts (tokens, ...); Bungalow encrypts it.
    """

    def __init__(self, user_id, user_name="", data=None):
        self.user_id = user_id
        self.user_name = user_name
        self.data = data


class Track:
    """Something a service can play: a URI its load_uri() accepts."""

    def __init__(self, uri, title="", artist=""):
        self.uri = uri
        self.title = title
        self.artist = artist


class Artist:
    """An artist in a catalogue. `id` is the catalogue's own id for it."""

    def __init__(self, id, name, isni=""):
        self.id = id
        self.name = name
        self.isni = isni


class Release:
    """A release in a catalogue. `artist` is the credit as displayed,
    `release_date` ISO 8601, possibly partial ("1977")."""

    def __init__(self, id, title, artist="", release_date="", upc="", cover_art_uri=""):
        self.id = id
        self.title = title
        self.artist = artist
        self.release_date = release_date
        self.upc = upc
        self.cover_art_uri = cover_art_uri


class Recording:
    """A recording in a catalogue. `artists` names the credited artists one by
    one; `artist`, the credit as displayed, defaults to them joined."""

    def __init__(self, id, title, artist="", isrc="", duration_ms=0, artists=()):
        self.id = id
        self.title = title
        self.artists = list(artists)
        self.artist = artist or ", ".join(self.artists)
        self.isrc = isrc
        self.duration_ms = duration_ms


# Playlist permissions, for Service.permissions().
READ, WRITE, DELETE, SHARE, FORK = 1, 2, 4, 8, 16


class PlaylistItem:
    """One entry of a playlist: the URI of what it refers to, plus what is
    known about it for showing it."""

    def __init__(self, uri, title="", creator="", duration_ms=0):
        self.uri = uri
        self.title = title
        self.creator = creator
        self.duration_ms = duration_ms


class Playlist:
    """A playlist as one of its revisions has it. `items` takes PlaylistItem
    or plain URIs."""

    def __init__(self, uri="", name="", items=(), description="", owner="", revision=""):
        self.uri = uri
        self.name = name
        self.items = [i if isinstance(i, PlaylistItem) else PlaylistItem(i) for i in items]
        self.description = description
        self.owner = owner
        self.revision = revision


class Change:
    """One change to a playlist. `kind` is "rename" or "describe" (with
    `text`), "insert" (`items` before `position`), "remove" (`count` items at
    `position`) or "move" (`count` items at `position`, put back at
    `destination`, an index into the list without them). A remove or move
    may also name the `items` it means; it then applies only where it finds
    them, so it can be replayed onto a playlist that has changed."""

    def __init__(self, kind, position=0, count=1, destination=0, items=(), text=""):
        self.kind = kind
        self.position = position
        self.count = count
        self.destination = destination
        self.items = [i if isinstance(i, PlaylistItem) else PlaylistItem(i) for i in items]
        self.text = text

    @staticmethod
    def rename(name): return Change("rename", text=name)
    @staticmethod
    def describe(description): return Change("describe", text=description)
    @staticmethod
    def insert(position, items): return Change("insert", position=position, items=items)
    @staticmethod
    def remove(position, count=1): return Change("remove", position=position, count=count)
    @staticmethod
    def move(position, count, destination):
        return Change("move", position=position, count=count, destination=destination)

    def apply(self, playlist):
        """Applies the change to `playlist`; ValueError when it doesn't fit."""
        items, n = playlist.items, len(playlist.items)
        if self.kind == "rename": playlist.name = self.text
        elif self.kind == "describe": playlist.description = self.text
        elif self.kind == "insert":
            if not 0 <= self.position <= n: raise ValueError("position out of range")
            items[self.position:self.position] = list(self.items)
        elif self.kind in ("remove", "move"):
            if self.count < 0 or self.position < 0 or self.position + self.count > n:
                raise ValueError("position out of range")
            if self.items and [i.uri for i in self.items] !=                     [i.uri for i in items[self.position:self.position + self.count]]:
                raise ValueError("the items have moved")
            block = items[self.position:self.position + self.count]
            del items[self.position:self.position + self.count]
            if self.kind == "move":
                if not 0 <= self.destination <= len(items): raise ValueError("destination out of range")
                items[self.destination:self.destination] = block
        else:
            raise ValueError("unknown change " + repr(self.kind))


class Revision:
    """A revision: changes made at once, on top of its parents' revisions.
    `timestamp` is in seconds since 1970."""

    def __init__(self, id, changes=(), parents=(), author="", timestamp=0, message=""):
        self.id = id
        self.changes = list(changes)
        self.parents = list(parents)
        self.author = author
        self.timestamp = timestamp
        self.message = message


class _NoPlayback:
    def state(self, state): pass
    def position(self, position_ms, duration_ms): pass
    def track(self, title, artist="", album=""): pass
    def error(self, message): pass
    def completed(self): pass


class Service:
    """Base class of a service. Override what the service can do:

    - login()                          -> it has accounts
    - load_uri() (and play(), ...)     -> it plays media
    - lookup() / lookup_by_title_artist(), with load_uri() -> it plays music
    - any search_*(), *_by_isni/upc/isrc() or *_by_artist/release()
                                       -> it is a music catalogue
    - match_playlist() (with playlist(), ...) -> it hosts playlists
    """

    id = ""            # stable and unique, e.g. "acme.stream"
    name = ""
    icon = ""          # path of an icon, optional
    supports_login = None   # None: yes exactly when login() is overridden

    #: Report playback here: state(), position(), track(), error(), completed().
    #: Safe to call from any thread.
    playback = _NoPlayback()

    _session = None

    # Lifecycle
    def on_create(self): pass
    def on_start(self): pass
    def on_stop(self): pass
    def on_destroy(self): pass

    # Sign-in. login() returns at once; call done.success(Session(...)) or
    # done.error("why") when the attempt finishes, from any thread.
    def login(self, done): done.error("This service has no sign-in")
    def logout(self): pass
    def is_logged_in(self): return self._session is not None
    def session(self): return self._session

    # Playback
    def accepts_uri(self, uri): return False
    def load_uri(self, uri): raise NotImplementedError
    def play(self): pass
    def pause(self): pass
    def stop(self): pass
    def seek(self, position_ms): pass
    def position_ms(self): return 0
    def duration_ms(self): return 0

    # Music: return a Track (or just its URI), or None. Called on a
    # background thread.
    def lookup(self, isrc): return None
    def lookup_by_title_artist(self, title, artist): return None

    # Catalogue: return lists of Artist / Release / Recording, or for a
    # lookup one of them or None. Called on a background thread; raise an
    # exception when the catalogue can't be asked.
    def search_artists(self, query): return []
    def search_releases(self, query): return []
    def search_recordings(self, query): return []
    def artist_by_isni(self, isni): return None
    def release_by_upc(self, upc): return None
    def recording_by_isrc(self, isrc): return None
    def releases_by_artist(self, artist_id, offset, limit): return []
    def recordings_by_release(self, release_id, offset, limit): return []

    # Playlists: match_playlist() says which playlist URIs the service hosts
    # (0: not this one; higher outranks other services). Every edit arrives
    # as a list of Change in apply_changes(). Reads and edits are called on
    # the UI thread, so keep them quick; sync(), fork() and request_merge()
    # are called on a background thread, as is create_playlist() for a
    # versioned service. Raise an exception to report a
    # failure; leave a method out (or raise NotImplementedError) when the
    # service can't do that.
    def match_playlist(self, uri): return 0
    def playlists(self): return []                       # the user's own: [Playlist]
    def playlist(self, uri): return None                 # Playlist or None
    def permissions(self, uri): return READ              # READ | WRITE | ...
    def create_playlist(self, name): raise NotImplementedError        # -> URI
    def delete_playlist(self, uri): raise NotImplementedError
    def apply_changes(self, uri, changes, message): raise NotImplementedError  # -> revision id or None

    # Revisions, for a service that is event sourced (like git): override
    # head(), revisions() and snapshot().
    def head(self, uri): raise NotImplementedError                    # -> revision id
    def revisions(self, uri, since, limit): raise NotImplementedError # -> [Revision], newest first
    def snapshot(self, uri, revision): raise NotImplementedError      # -> Playlist or None
    def receive_revisions(self, uri, revisions): raise NotImplementedError  # -> new head
    def sync(self, uri): raise NotImplementedError                    # -> whether it changed
    def fork(self, uri): raise NotImplementedError                    # -> the fork's URI
    def request_merge(self, uri, title, body): raise NotImplementedError    # -> URL

    # -- Called by the host ---------------------------------------------------
    def _host_caps(self):
        cls, caps = type(self), 0
        if cls.login is not Service.login: caps |= 1
        if cls.load_uri is not Service.load_uri: caps |= 2
        if (cls.lookup is not Service.lookup
                or cls.lookup_by_title_artist is not Service.lookup_by_title_artist): caps |= 4
        if any(getattr(cls, method) is not getattr(Service, method) for method in _CATALOGUE): caps |= 8
        if cls.match_playlist is not Service.match_playlist: caps |= 16
        return caps

    def _host_supports_login(self):
        if self.supports_login is None: return bool(self._host_caps() & 1)
        return bool(self.supports_login)

    def _host_login(self, native): self.login(_Login(self, native))

    def _host_logout(self):
        try:
            self.logout()
        finally:
            self._session = None

    def _host_session(self):
        return _pack_session(self.session() if self.is_logged_in() else None)

    def _host_lookup(self, isrc): return _pack_track(self.lookup(isrc))

    def _host_lookup_by_title_artist(self, title, artist):
        return _pack_track(self.lookup_by_title_artist(title, artist))

    def _host_catalogue(self, method, *args):
        """The catalogue method's answer as a list of tuples."""
        kind, single = _CATALOGUE[method]
        found = getattr(self, method)(*args)
        if single: found = [] if found is None else [found]
        return [_pack_entity(kind, entity) for entity in found or ()]

    def _host_playlist_features(self):
        overrides = lambda *names: any(getattr(type(self), n) is not getattr(Service, n) for n in names)
        features = 0
        if overrides("create_playlist"): features |= 1
        if overrides("head", "revisions", "snapshot"): features |= 2
        if overrides("fork"): features |= 4
        if overrides("request_merge"): features |= 8
        return features

    def _host_playlist(self, method, *args):
        """A playlist method's answer: (0, text), (1, None) for none, (2, None) for not implemented."""
        if getattr(type(self), method) is getattr(Service, method) and method not in ("playlists", "playlist"):
            return (2, None)
        if method == "apply_changes":
            args = (args[0], [_change_from(c) for c in _json.loads(args[1])], args[2])
        elif method == "receive_revisions":
            args = (args[0], [_revision_from(r) for r in _json.loads(args[1])])
        try:
            result = getattr(self, method)(*args)
        except NotImplementedError:
            return (2, None)
        if method == "sync": return (0, "1" if result else "0")
        if result is None: return (1, None)
        if method == "playlists": return (0, _json.dumps([_pack_playlist(p) for p in result]))
        if method in ("playlist", "snapshot"): return (0, _json.dumps(_pack_playlist(result)))
        if method == "revisions": return (0, _json.dumps([_pack_revision(r) for r in result]))
        return (0, str(result))


# Catalogue methods: what they return, and whether it is just one.
_CATALOGUE = {
    "search_artists": (Artist, False),
    "search_releases": (Release, False),
    "search_recordings": (Recording, False),
    "artist_by_isni": (Artist, True),
    "release_by_upc": (Release, True),
    "recording_by_isrc": (Recording, True),
    "releases_by_artist": (Release, False),
    "recordings_by_release": (Recording, False),
}
)PY"
// In two literals: MSVC limits the length of one.
R"PY(
def _text(value):
    return "" if value is None else str(value)


def _pack_entity(kind, e):
    if not isinstance(e, kind): raise TypeError("expected a bungalow." + kind.__name__)
    if kind is Artist: return (_text(e.id), _text(e.isni), _text(e.name))
    if kind is Release:
        return tuple(map(_text, (e.id, e.upc, e.title, e.artist, e.release_date, e.cover_art_uri)))
    return (_text(e.id), _text(e.isrc), _text(e.title), _text(e.artist), int(e.duration_ms or 0),
            [_text(name) for name in e.artists])


class _Login:
    def __init__(self, service, native):
        self._service, self._native = service, native

    def success(self, session):
        packed = _pack_session(session)
        if packed is None: raise TypeError("success() takes a bungalow.Session")
        self._service._session = session
        self._native.success(*packed)

    def error(self, message):
        self._native.error(str(message))


def _pack_session(session):
    if session is None: return None
    if not isinstance(session, Session): raise TypeError("expected a bungalow.Session")
    data = None if session.data is None else _json.dumps(session.data)
    return (str(session.user_id), str(session.user_name), data)


def _pack_track(track):
    if track is None: return None
    if isinstance(track, str): return (track, "", "")
    if isinstance(track, Track): return (str(track.uri), str(track.title), str(track.artist))
    raise TypeError("expected a bungalow.Track, a URI or None")


def _pack_item(item):
    if isinstance(item, str): return {"uri": item}
    if not isinstance(item, PlaylistItem): raise TypeError("expected a bungalow.PlaylistItem or a URI")
    packed = {"uri": _text(item.uri)}
    if item.title: packed["title"] = _text(item.title)
    if item.creator: packed["creator"] = _text(item.creator)
    if item.duration_ms: packed["durationMs"] = int(item.duration_ms)
    return packed


def _item_from(packed):
    if isinstance(packed, str): return PlaylistItem(packed)
    return PlaylistItem(packed["uri"], packed.get("title", ""), packed.get("creator", ""),
                        packed.get("durationMs", 0))


def _pack_playlist(p):
    if not isinstance(p, Playlist): raise TypeError("expected a bungalow.Playlist")
    return {"uri": _text(p.uri), "name": _text(p.name), "description": _text(p.description),
            "owner": _text(p.owner), "revision": _text(p.revision), "items": [_pack_item(i) for i in p.items]}


def _pack_change(c):
    if not isinstance(c, Change): raise TypeError("expected a bungalow.Change")
    if c.kind == "rename": return {"op": "rename", "name": _text(c.text)}
    if c.kind == "describe": return {"op": "describe", "description": _text(c.text)}
    if c.kind == "insert": return {"op": "insert", "position": int(c.position), "items": [_pack_item(i) for i in c.items]}
    if c.kind in ("remove", "move"):
        packed = {"op": c.kind, "position": int(c.position), "count": int(c.count)}
        if c.kind == "move": packed["destination"] = int(c.destination)
        if c.items: packed["items"] = [_pack_item(i) for i in c.items]
        return packed
    raise ValueError("unknown change " + repr(c.kind))


def _change_from(packed):
    op = packed["op"]
    if op == "rename": return Change.rename(packed.get("name", ""))
    if op == "describe": return Change.describe(packed.get("description", ""))
    if op == "insert": return Change.insert(packed.get("position", 0), [_item_from(i) for i in packed.get("items", [])])
    if op in ("remove", "move"):
        return Change(op, position=packed.get("position", 0), count=packed.get("count", 1),
                      destination=packed.get("destination", 0),
                      items=[_item_from(i) for i in packed.get("items", [])])
    raise ValueError("unknown change " + repr(op))


def _pack_revision(r):
    if not isinstance(r, Revision): raise TypeError("expected a bungalow.Revision")
    return {"id": _text(r.id), "parents": [_text(p) for p in r.parents], "author": _text(r.author),
            "timestamp": int(r.timestamp or 0), "message": _text(r.message),
            "changes": [_pack_change(c) for c in r.changes]}


def _revision_from(packed):
    return Revision(packed.get("id", ""), [_change_from(c) for c in packed.get("changes", [])],
                    packed.get("parents", []), packed.get("author", ""), packed.get("timestamp", 0),
                    packed.get("message", ""))
)PY"
R"PY(

def _load(path, module_name):
    """Imports the plugin at `path` (a .py file or a package folder)."""
    package = _os.path.isdir(path)
    source = _os.path.join(path, "__init__.py") if package else path
    spec = _util.spec_from_file_location(
        module_name, source, submodule_search_locations=[path] if package else None)
    module = _util.module_from_spec(spec)
    _sys.modules[module_name] = module
    try:
        spec.loader.exec_module(module)
        if not callable(getattr(module, "activate", None)):
            raise TypeError("a Bungalow plugin defines activate(context)")
    except BaseException:
        _sys.modules.pop(module_name, None)
        raise
    return module
)PY";

constexpr int kCapAuth = 1;
constexpr int kCapMedia = 2;
constexpr int kCapMusic = 4;
constexpr int kCapCatalogue = 8;
constexpr int kCapPlaylist = 16;

void report(const std::string& where, const std::string& what) {
    std::cerr << "[python plugin] " << where << ": " << what << std::endl;
}

/// Runs `fn` (which returns a Result) with the GIL held; a Python exception
/// becomes kFail and is written to stderr.
template <class Fn> Result guarded(const char* where, Fn&& fn) {
    py::gil_scoped_acquire gil;
    try {
        return fn();
    } catch (py::error_already_set& e) {
        report(where, e.what());
    } catch (const std::exception& e) {
        report(where, e.what());
    }
    return kFail;
}

std::string text(const py::handle& value) {
    return value.is_none() ? std::string() : std::string(py::str(value));
}

// ── Native objects handed to Python (module _bungalow) ───────────────────────

/// A session as plain data, so the host can read it without entering Python.
class SnapshotSession final : public ComObject<ISession> {
public:
    SnapshotSession(std::string id, std::string name, std::optional<std::string> data)
        : m_id(std::move(id)), m_name(std::move(name)), m_data(std::move(data)) {}

    Result BUNGALOW_CALL GetUserId(IString** out) override { return returnString(m_id, out); }
    Result BUNGALOW_CALL GetUserDisplayName(IString** out) override { return returnString(m_name, out); }
    Result BUNGALOW_CALL GetData(IString** out) override {
        if (!out) return kPointer;
        *out = nullptr;
        return m_data ? returnString(*m_data, out) : kFalse;
    }

private:
    std::string                m_id;
    std::string                m_name;
    std::optional<std::string> m_data;
};

struct NativeLogin {
    ComPtr<ILoginCallback> callback;

    void success(const std::string& id, const std::string& name, std::optional<std::string> data) {
        auto session = make<SnapshotSession>(id, name, std::move(data));
        callback->OnSuccess(session.get());
    }
    void error(const std::string& message) { callback->OnError(message.c_str()); }
};

struct NativePlayback {
    std::mutex                mutex;
    ComPtr<IPlaybackListener> listener;

    ComPtr<IPlaybackListener> get() {
        std::lock_guard<std::mutex> lock(mutex);
        return listener;
    }
    void set(IPlaybackListener* l) {
        std::lock_guard<std::mutex> lock(mutex);
        listener = ComPtr<IPlaybackListener>(l);
    }
    void state(int value) {
        if (auto l = get()) l->OnStateChanged(value);
    }
    void position(int positionMs, int durationMs) {
        if (auto l = get()) l->OnPositionChanged(positionMs, durationMs);
    }
    void track(const std::string& title, const std::string& artist, const std::string& album) {
        if (auto l = get()) l->OnTrackChanged(title.c_str(), artist.c_str(), album.c_str());
    }
    void error(const std::string& message) {
        if (auto l = get()) l->OnError(message.c_str());
    }
    void completed() {
        if (auto l = get()) l->OnCompleted();
    }
};

struct NativeContext {
    IApplicationContext* context = nullptr; // null once activate() returned
    std::string          id;

    void registerService(py::object service);
};

// ── PyService ────────────────────────────────────────────────────────────────

class PyService final
    : public ComObject<IService, IAuthAspect, IMediaService, IMusicService, ICatalogueService, IPlaylistService> {
public:
    /// GIL held.
    PyService(py::object object, int caps)
        : m_object(std::move(object)), m_caps(caps), m_playback(std::make_shared<NativePlayback>()) {
        if (m_caps & kCapMedia) m_object.attr("playback") = py::cast(m_playback);
    }

    ~PyService() override {
        if (!Py_IsInitialized()) {
            m_object.release(); // the interpreter is gone, and the object with it
            return;
        }
        py::gil_scoped_acquire gil;
        m_object = py::object();
    }

    /// Answers only the capabilities the Python class overrides.
    Result BUNGALOW_CALL QueryInterface(const Guid& iid, void** out) override {
        const bool refused = (iid == IID_IAuthAspect && !(m_caps & kCapAuth)) ||
                             (iid == IID_IMediaService && !(m_caps & kCapMedia)) ||
                             (iid == IID_IMusicService && !(m_caps & kCapMusic)) ||
                             (iid == IID_ICatalogueService && !(m_caps & kCapCatalogue)) ||
                             (iid == IID_IPlaylistService && !(m_caps & kCapPlaylist));
        if (refused) {
            if (out) *out = nullptr;
            return kNoInterface;
        }
        return ComObject::QueryInterface(iid, out);
    }

    // IAspect / IService
    Result BUNGALOW_CALL GetId(IString** out) override { return attribute("id", out); }
    Result BUNGALOW_CALL GetName(IString** out) override { return attribute("name", out); }
    Result BUNGALOW_CALL GetIconPath(IString** out) override { return attribute("icon", out); }
    Result BUNGALOW_CALL OnCreate() override { return call("on_create"); }
    Result BUNGALOW_CALL OnStart() override { return call("on_start"); }
    Result BUNGALOW_CALL OnStop() override { return call("on_stop"); }
    Result BUNGALOW_CALL OnDestroy() override { return call("on_destroy"); }

    // IAuthAspect
    Result BUNGALOW_CALL SupportsLogin(int32_t* out) override { return boolean("_host_supports_login", out); }
    Result BUNGALOW_CALL Login(ILoginCallback* callback) override {
        if (!callback) return kPointer;
        return guarded("login", [&] {
            auto native = std::make_shared<NativeLogin>();
            native->callback = ComPtr<ILoginCallback>(callback);
            m_object.attr("_host_login")(native);
            return kOk;
        });
    }
    Result BUNGALOW_CALL Logout() override { return call("_host_logout"); }
    Result BUNGALOW_CALL IsLoggedIn(int32_t* out) override { return boolean("is_logged_in", out); }
    Result BUNGALOW_CALL GetSession(ISession** out) override {
        if (!out) return kPointer;
        *out = nullptr;
        return guarded("session", [&] {
            py::object packed = m_object.attr("_host_session")();
            if (packed.is_none()) return kFalse;
            auto t = packed.cast<std::tuple<std::string, std::string, std::optional<std::string>>>();
            *out = new SnapshotSession(std::get<0>(t), std::get<1>(t), std::get<2>(t));
            return kOk;
        });
    }

    // IMediaService
    Result BUNGALOW_CALL SetPlaybackListener(IPlaybackListener* listener) override {
        m_playback->set(listener);
        return kOk;
    }
    Result BUNGALOW_CALL AcceptsUri(const char* uri, int32_t* out) override {
        if (!uri || !out) return kPointer;
        return guarded("accepts_uri", [&] {
            *out = m_object.attr("accepts_uri")(uri).cast<bool>() ? 1 : 0;
            return kOk;
        });
    }
    Result BUNGALOW_CALL LoadUri(const char* uri) override {
        if (!uri) return kPointer;
        return guarded("load_uri", [&] {
            m_object.attr("load_uri")(uri);
            return kOk;
        });
    }
    Result BUNGALOW_CALL Play() override { return call("play"); }
    Result BUNGALOW_CALL Pause() override { return call("pause"); }
    Result BUNGALOW_CALL Stop() override { return call("stop"); }
    Result BUNGALOW_CALL Seek(int32_t positionMs) override {
        return guarded("seek", [&] {
            m_object.attr("seek")(positionMs);
            return kOk;
        });
    }
    Result BUNGALOW_CALL GetPositionMs(int32_t* out) override { return integer("position_ms", out); }
    Result BUNGALOW_CALL GetDurationMs(int32_t* out) override { return integer("duration_ms", out); }

    // IMusicService
    Result BUNGALOW_CALL Lookup(const char* isrc, IString** outUri, IString** outTitle,
                                IString** outArtist) override {
        if (!isrc) return kPointer;
        return guarded("lookup", [&] {
            return track(m_object.attr("_host_lookup")(isrc), outUri, outTitle, outArtist);
        });
    }
    Result BUNGALOW_CALL LookupByTitleArtist(const char* title, const char* artist, IString** outUri,
                                             IString** outTitle, IString** outArtist) override {
        if (!title) return kPointer;
        return guarded("lookup_by_title_artist", [&] {
            return track(m_object.attr("_host_lookup_by_title_artist")(title, artist ? artist : ""), outUri,
                         outTitle, outArtist);
        });
    }

    // ICatalogueService
    Result BUNGALOW_CALL SearchArtists(const char* query, ICatalogueResults* results) override {
        return artists("search_artists", results, query);
    }
    Result BUNGALOW_CALL SearchReleases(const char* query, ICatalogueResults* results) override {
        return releases("search_releases", results, query);
    }
    Result BUNGALOW_CALL SearchRecordings(const char* query, ICatalogueResults* results) override {
        return recordings("search_recordings", results, query);
    }
    Result BUNGALOW_CALL LookupArtistByIsni(const char* isni, ICatalogueResults* results) override {
        return artists("artist_by_isni", results, isni);
    }
    Result BUNGALOW_CALL LookupReleaseByUpc(const char* upc, ICatalogueResults* results) override {
        return releases("release_by_upc", results, upc);
    }
    Result BUNGALOW_CALL LookupRecordingByIsrc(const char* isrc, ICatalogueResults* results) override {
        return recordings("recording_by_isrc", results, isrc);
    }
    Result BUNGALOW_CALL BrowseReleasesByArtist(const char* artistId, int32_t offset, int32_t limit,
                                                ICatalogueResults* results) override {
        return releases("releases_by_artist", results, artistId, offset, limit);
    }
    Result BUNGALOW_CALL BrowseRecordingsByRelease(const char* releaseId, int32_t offset, int32_t limit,
                                                   ICatalogueResults* results) override {
        return recordings("recordings_by_release", results, releaseId, offset, limit);
    }

    // IPlaylistService
    Result BUNGALOW_CALL MatchUri(const char* uri, int32_t* outScore) override {
        if (!uri || !outScore) return kPointer;
        return guarded("match_playlist", [&] {
            *outScore = m_object.attr("match_playlist")(uri).cast<int32_t>();
            return kOk;
        });
    }
    Result BUNGALOW_CALL GetFeatures(uint32_t* out) override {
        if (!out) return kPointer;
        return guarded("playlist features", [&] {
            *out = m_object.attr("_host_playlist_features")().cast<uint32_t>();
            return kOk;
        });
    }
    Result BUNGALOW_CALL GetPlaylists(IString** outJson, IString** outError) override {
        return playlistCall("playlists", outJson, outError);
    }
    Result BUNGALOW_CALL GetPlaylist(const char* uri, IString** outJson, IString** outError) override {
        if (!uri) return kPointer;
        return playlistCall("playlist", outJson, outError, uri);
    }
    Result BUNGALOW_CALL GetPermissions(const char* uri, uint32_t* out) override {
        if (!uri || !out) return kPointer;
        return guarded("permissions", [&] {
            *out = m_object.attr("permissions")(uri).cast<uint32_t>();
            return kOk;
        });
    }
    Result BUNGALOW_CALL CreatePlaylist(const char* name, IString** outUri, IString** outError) override {
        if (!name) return kPointer;
        return playlistCall("create_playlist", outUri, outError, name);
    }
    Result BUNGALOW_CALL DeletePlaylist(const char* uri, IString** outError) override {
        if (!uri) return kPointer;
        const Result result = playlistCall("delete_playlist", nullptr, outError, uri);
        return result == kFalse ? kOk : result;
    }
    Result BUNGALOW_CALL ApplyChanges(const char* uri, const char* changesJson, const char* message,
                                      IString** outRevision, IString** outError) override {
        if (!uri || !changesJson) return kPointer;
        return playlistCall("apply_changes", outRevision, outError, uri, changesJson, message ? message : "");
    }
    Result BUNGALOW_CALL GetHead(const char* uri, IString** out, IString** outError) override {
        if (!uri) return kPointer;
        return playlistCall("head", out, outError, uri);
    }
    Result BUNGALOW_CALL GetRevisions(const char* uri, const char* since, int32_t limit, IString** outJson,
                                      IString** outError) override {
        if (!uri) return kPointer;
        return playlistCall("revisions", outJson, outError, uri, since ? since : "", limit);
    }
    Result BUNGALOW_CALL GetSnapshot(const char* uri, const char* revision, IString** outJson,
                                     IString** outError) override {
        if (!uri || !revision) return kPointer;
        return playlistCall("snapshot", outJson, outError, uri, revision);
    }
    Result BUNGALOW_CALL ReceiveRevisions(const char* uri, const char* revisionsJson, IString** outHead,
                                          IString** outError) override {
        if (!uri || !revisionsJson) return kPointer;
        return playlistCall("receive_revisions", outHead, outError, uri, revisionsJson);
    }
    Result BUNGALOW_CALL Sync(const char* uri, int32_t* outChanged, IString** outError) override {
        if (!uri || !outChanged) return kPointer;
        ComPtr<IString> answer;
        const Result result = playlistCall("sync", answer.put(), outError, uri);
        *outChanged = toStd(answer.get()) == "1" ? 1 : 0;
        return result;
    }
    Result BUNGALOW_CALL Fork(const char* uri, IString** outUri, IString** outError) override {
        if (!uri) return kPointer;
        return playlistCall("fork", outUri, outError, uri);
    }
    Result BUNGALOW_CALL RequestMerge(const char* uri, const char* title, const char* body, IString** outUrl,
                                      IString** outError) override {
        if (!uri) return kPointer;
        return playlistCall("request_merge", outUrl, outError, uri, title ? title : "", body ? body : "");
    }

private:
    /// Calls a playlist method through _host_playlist: kOk with its answer in
    /// `out`, kFalse for none, kNotImpl when the service doesn't have it. An
    /// exception it raises fails the call and is what the user is told.
    template <class... Args>
    Result playlistCall(const char* method, IString** out, IString** outError, Args... args) {
        if (out) *out = nullptr;
        if (outError) *outError = nullptr;
        py::gil_scoped_acquire gil;
        std::string message;
        try {
            const auto answer = m_object.attr("_host_playlist")(method, args...)
                                    .template cast<std::pair<int, std::optional<std::string>>>();
            if (answer.first == 2) return kNotImpl;
            if (answer.first == 1 || !answer.second) return kFalse;
            if (out) returnString(*answer.second, out);
            return kOk;
        } catch (py::error_already_set& e) {
            report(method, e.what());
            message = text(e.value());
        } catch (const std::exception& e) {
            report(method, e.what());
            message = e.what();
        }
        if (outError) returnString(message, outError);
        return kFail;
    }

    /// Calls a catalogue method and hands each tuple of its answer to `add`.
    /// An exception it raises is what the user is told.
    template <class Tuple, class Add, class... Args>
    Result catalogue(const char* method, ICatalogueResults* results, Add add, const char* key, Args... args) {
        if (!key || !results) return kPointer;
        return guarded(method, [&] {
            try {
                // Converted before any is added: a bad entry fails the call whole.
                const auto found =
                    m_object.attr("_host_catalogue")(method, key, args...).template cast<std::vector<Tuple>>();
                for (const Tuple& entry : found) add(entry);
                return kOk;
            } catch (py::error_already_set& e) {
                results->SetError(text(e.value()).c_str());
                throw;
            }
        });
    }

    template <class... Args>
    Result artists(const char* method, ICatalogueResults* results, const char* key, Args... args) {
        using Tuple = std::tuple<std::string, std::string, std::string>;
        return catalogue<Tuple>(method, results, [results](const Tuple& t) {
            const auto& [id, isni, name] = t;
            results->AddArtist(id.c_str(), isni.c_str(), name.c_str());
        }, key, args...);
    }

    template <class... Args>
    Result releases(const char* method, ICatalogueResults* results, const char* key, Args... args) {
        using Tuple = std::tuple<std::string, std::string, std::string, std::string, std::string, std::string>;
        return catalogue<Tuple>(method, results, [results](const Tuple& t) {
            const auto& [id, upc, title, artist, date, cover] = t;
            results->AddRelease(id.c_str(), upc.c_str(), title.c_str(), artist.c_str(), date.c_str(),
                                cover.c_str());
        }, key, args...);
    }

    template <class... Args>
    Result recordings(const char* method, ICatalogueResults* results, const char* key, Args... args) {
        using Tuple = std::tuple<std::string, std::string, std::string, std::string, int32_t,
                                 std::vector<std::string>>;
        return catalogue<Tuple>(method, results, [results](const Tuple& t) {
            const auto& [id, isrc, title, artist, duration, names] = t;
            std::vector<const char*> credits;
            for (const std::string& name : names) credits.push_back(name.c_str());
            results->AddRecording(id.c_str(), isrc.c_str(), title.c_str(), artist.c_str(), duration,
                                  credits.data(), static_cast<uint32_t>(credits.size()));
        }, key, args...);
    }

    Result attribute(const char* name, IString** out) {
        if (!out) return kPointer;
        *out = nullptr;
        return guarded(name, [&] {
            const std::string value = text(m_object.attr(name));
            return value.empty() ? kFalse : returnString(value, out);
        });
    }
    Result call(const char* method) {
        return guarded(method, [&] {
            m_object.attr(method)();
            return kOk;
        });
    }
    Result boolean(const char* method, int32_t* out) {
        if (!out) return kPointer;
        return guarded(method, [&] {
            *out = m_object.attr(method)().cast<bool>() ? 1 : 0;
            return kOk;
        });
    }
    Result integer(const char* method, int32_t* out) {
        if (!out) return kPointer;
        return guarded(method, [&] {
            *out = m_object.attr(method)().cast<int32_t>();
            return kOk;
        });
    }
    static Result track(const py::object& packed, IString** outUri, IString** outTitle, IString** outArtist) {
        if (packed.is_none()) return kFalse;
        auto t = packed.cast<std::tuple<std::string, std::string, std::string>>();
        if (std::get<0>(t).empty()) return kFalse;
        returnString(std::get<0>(t), outUri);
        returnString(std::get<1>(t), outTitle);
        returnString(std::get<2>(t), outArtist);
        return kOk;
    }

    py::object                      m_object;
    int                             m_caps;
    std::shared_ptr<NativePlayback> m_playback;
};

void NativeContext::registerService(py::object service) {
    if (!context) throw std::runtime_error("the context is only valid inside activate()");
    if (!py::hasattr(service, "_host_caps")) throw py::type_error("register_service() takes a bungalow.Service");
    if (text(service.attr("id")).empty()) throw py::value_error("the service has no id");

    const int caps = service.attr("_host_caps")().cast<int>();
    auto wrapped = make<PyService>(std::move(service), caps);
    if (failed(context->RegisterService(wrapped.get())))
        throw std::runtime_error("Bungalow refused the service (is its id already taken?)");
}

// ── PyApplication ────────────────────────────────────────────────────────────

class PyApplication final : public ComObject<IApplication> {
public:
    /// GIL held.
    PyApplication(py::object module, std::string id, std::string name, std::string version)
        : m_module(std::move(module)), m_id(std::move(id)), m_name(std::move(name)),
          m_version(std::move(version)) {}

    ~PyApplication() override {
        if (!Py_IsInitialized()) {
            m_module.release();
            return;
        }
        py::gil_scoped_acquire gil;
        m_module = py::object();
    }

    Result BUNGALOW_CALL GetId(IString** out) override { return returnString(m_id, out); }
    Result BUNGALOW_CALL GetName(IString** out) override { return returnString(m_name, out); }
    Result BUNGALOW_CALL GetVersion(IString** out) override { return returnString(m_version, out); }

    Result BUNGALOW_CALL OnActivate(IApplicationContext* context) override {
        if (!context) return kPointer;
        auto native = std::make_shared<NativeContext>();
        native->context = context;
        native->id = m_id;
        const Result result = guarded("activate", [&] {
            m_module.attr("activate")(native);
            return kOk;
        });
        native->context = nullptr; // a plugin that kept it gets an error
        return result;
    }

    Result BUNGALOW_CALL OnDeactivate() override {
        return guarded("deactivate", [&] {
            if (py::hasattr(m_module, "deactivate")) m_module.attr("deactivate")();
            return kOk;
        });
    }

private:
    py::object  m_module;
    std::string m_id;
    std::string m_name;
    std::string m_version;
};

std::string moduleNameFor(const fs::path& path) {
    std::string name = "bungalow_plugin_" + path.stem().u8string();
    for (char& c : name)
        if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '_')) c = '_';
    return name;
}

bool isPythonPlugin(const fs::path& path) {
    const std::string name = path.filename().u8string();
    if (name.empty() || name[0] == '_' || name[0] == '.') return false;
    std::error_code ec;
    if (fs::is_directory(path, ec)) return fs::exists(path / "__init__.py", ec);
    std::string ext = path.extension().u8string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return static_cast<char>(::tolower(c)); });
    return ext == ".py";
}

} // namespace

PYBIND11_EMBEDDED_MODULE(_bungalow, m) {
    py::class_<NativeLogin, std::shared_ptr<NativeLogin>>(m, "Login")
        .def("success", &NativeLogin::success)
        .def("error", &NativeLogin::error);

    py::class_<NativePlayback, std::shared_ptr<NativePlayback>>(m, "Playback")
        .def("state", &NativePlayback::state)
        .def("position", &NativePlayback::position)
        .def("track", &NativePlayback::track, py::arg("title"), py::arg("artist") = "", py::arg("album") = "")
        .def("error", &NativePlayback::error)
        .def("completed", &NativePlayback::completed);

    py::class_<NativeContext, std::shared_ptr<NativeContext>>(m, "Context")
        .def_readonly("id", &NativeContext::id)
        .def("register_service", &NativeContext::registerService);
}

// ── PythonHost ───────────────────────────────────────────────────────────────

struct PythonHost::Impl {
    // Declared in this order: the interpreter outlives the objects below.
    std::unique_ptr<py::scoped_interpreter>  interpreter;
    py::object                               load;     // bungalow._load
    std::unique_ptr<py::gil_scoped_release>  released; // while the host runs

    ~Impl() {
        released.reset(); // take the GIL back for the teardown
        load = py::object();
    }
};

bool PythonHost::available() { return true; }

std::unique_ptr<PythonHost> PythonHost::create(const fs::path& home, std::string* error) {
    auto fail = [&](const std::string& message) {
        if (error) *error = message;
        return nullptr;
    };
    if (Py_IsInitialized()) return fail("Python is already running");

    std::error_code ec;
    const fs::path lib = home / "Lib";
    if (!fs::exists(lib / "encodings", ec))
        return fail("The Python standard library was not found in " + lib.u8string());

    auto impl = std::make_unique<Impl>();
    try {
        // Isolated: no environment variables, no user site-packages, no registry.
        PyConfig config;
        PyConfig_InitIsolatedConfig(&config);
        PyConfig_SetString(&config, &config.home, home.wstring().c_str());
        config.module_search_paths_set = 1;
        PyWideStringList_Append(&config.module_search_paths, lib.wstring().c_str());
        // Compiled standard modules (.pyd), where Python is a shared library.
        PyWideStringList_Append(&config.module_search_paths, (home / "DLLs").wstring().c_str());
        PyWideStringList_Append(&config.module_search_paths, (lib / "site-packages").wstring().c_str());
        impl->interpreter = std::make_unique<py::scoped_interpreter>(&config, 0, nullptr, false);

        py::module_::import("_bungalow"); // registers the native types passed to Python below

        // The `bungalow` module plugins import.
        py::module_ module = py::reinterpret_borrow<py::module_>(
            py::module_::import("types").attr("ModuleType")("bungalow"));
        py::exec(kBungalowModule, module.attr("__dict__"));
        py::module_::import("sys").attr("modules")["bungalow"] = module;
        impl->load = module.attr("_load");
    } catch (const std::exception& e) {
        const std::string message = e.what();
        impl->load = py::object();
        impl.reset();
        return fail("Python could not be started: " + message);
    }

    impl->released = std::make_unique<py::gil_scoped_release>();
    return std::unique_ptr<PythonHost>(new PythonHost(std::move(impl)));
}

PythonHost::PythonHost(std::unique_ptr<Impl> impl) : m_impl(std::move(impl)) {}
PythonHost::~PythonHost() = default;

int PythonHost::loadDirectory(const fs::path& dir, PluginManager& plugins, PluginSource source) {
    std::error_code ec;
    if (!fs::is_directory(dir, ec)) return 0;

    std::vector<fs::path> found;
    for (const fs::directory_entry& item : fs::directory_iterator(dir, ec))
        if (isPythonPlugin(item.path())) found.push_back(item.path());
    std::sort(found.begin(), found.end());

    int loaded = 0;
    for (const fs::path& path : found) {
        std::string error;
        if (loadFile(path, plugins, source, &error)) ++loaded;
        else report(path.filename().u8string(), error);
    }
    return loaded;
}

bool PythonHost::loadFile(const fs::path& path, PluginManager& plugins, PluginSource source, std::string* error) {
    ComPtr<IApplication> application;
    {
        py::gil_scoped_acquire gil;
        try {
            const std::string moduleName = moduleNameFor(path);
            py::object module = m_impl->load(fs::absolute(path).u8string(), moduleName);

            const std::string stem = path.stem().u8string();
            auto constant = [&](const char* name, const std::string& fallback) {
                const std::string value = py::hasattr(module, name) ? text(module.attr(name)) : std::string();
                return value.empty() ? fallback : value;
            };
            application = ComPtr<IApplication>::adopt(new PyApplication(
                module, constant("ID", "py." + stem), constant("NAME", stem), constant("VERSION", "0.0.0")));
        } catch (const std::exception& e) {
            if (error) *error = e.what();
            return false;
        }
    }
    // Outside the GIL scope: activation re-enters Python through the COM objects.
    return plugins.addApplication(std::move(application), error, source, path);
}

} // namespace plugin
} // namespace space

#endif // BUNGALOW_PYTHON

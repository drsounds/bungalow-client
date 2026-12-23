---
title: Plugins
sidebar_position: 8
---

# Plugins

A plugin is a shared library, or a Python file, that adds **Services** to the client: a streaming
back-end, a store, a music catalogue, anything with a sign-in or playback. It talks to the client
only through COM interfaces, so it can be built with any compiler and shipped
separately from the application.

This is the native counterpart of the legacy Java `Application` /
`ApplicationContext` / `ApplicationManager` design.

| Legacy Java | Native |
|-------------|--------|
| `Application` (plugin entry class) | `com::IApplication` |
| `ApplicationContext` (recording registration surface) | `com::IApplicationContext` |
| `ApplicationManifest` (id, name, version in the jar manifest) | `IApplication::GetId` / `GetName` / `GetVersion` |
| `ApplicationLoader` + `ApplicationManager` | `plugin::PluginManager` |
| jars in `<app>/apps` and `~/Bungalow` | libraries in `<app>/Apps` and `~/Bungalow` |

Headers: `bungalow/include/plugin/`.

## The interfaces

`BungalowPlugin.h` is the whole contract. It is self-contained (no STL, no
other Bungalow header) and mirrors the native classes:

| Native class | COM interface |
|--------------|---------------|
| `aspect::Aspect` | `IAspect` |
| `service::Service` | `IService` |
| `service::AuthAspect` | `IAuthAspect`, with `ISession` and `ILoginCallback` |
| `service::MediaService` | `IMediaService`, with `IPlaybackListener` |
| `service::MusicService` | `IMusicService` |
| `service::MusicCatalogueService` | `ICatalogueService`, with `ICatalogueResults` |
| `service::PlaylistService` | `IPlaylistService` |
| `feature::Feature` | `IFeature` |
| `concepts::Concept` | `IConcept`, with `IConceptContext` |

The usual COM rules apply: `IUnknown` is binary compatible with the Windows
one, every method returns an HRESULT-style `Result`, interface out parameters
come back AddRef'ed, strings are UTF-8 (`IString` going out), and nothing
throws across the boundary. Capabilities are discovered with `QueryInterface`:
a service that plays music answers `IID_IMediaService` and `IID_IMusicService`,
a music catalogue `IID_ICatalogueService`, a playlist host `IID_IPlaylistService`,
one with accounts `IID_IAuthAspect`.

`PluginSupport.h` is optional and header-only: `ComPtr`, a `ComObject<…>` base
that supplies reference counting and `QueryInterface`, and string helpers.

:::note
`IFeature` and `IConcept` are defined, but the host does not accept them yet:
`RegisterFeature` and `RegisterConcept` return `kNotImpl`. Native views cannot
cross the plugin boundary.
:::

## Writing a plugin

A plugin exports one function and returns its `IApplication` from it:

```cpp
#include "plugin/BungalowPlugin.h"
#include "plugin/PluginSupport.h"
using namespace space::com;

class MyService : public ComObject<IService, IAuthAspect, IMediaService, IMusicService> { … };

class MyApplication : public ComObject<IApplication> {
    Result BUNGALOW_CALL GetId(IString** out) override { return returnString("com.acme.stream", out); }
    …
    Result BUNGALOW_CALL OnActivate(IApplicationContext* context) override {
        auto service = make<MyService>();
        return context->RegisterService(service.get());
    }
};

BUNGALOW_PLUGIN_EXPORT Result BungalowCreateApplication(uint32_t abiVersion, IApplication** out) {
    if (abiVersion != kAbiVersion) return kFail;
    *out = new MyApplication();
    return kOk;
}
```

`bungalow/examples/plugin/SamplePlugin.cpp` is a complete one; the test suite
builds it as `bungalow-sample-plugin` and loads it.

Put the library in `<app>/Apps` or `~/Bungalow`. Libraries directly inside
those folders are loaded at startup; ones that do not export
`BungalowCreateApplication` are skipped.

## App settings

A plugin can declare settings that the user edits in **Settings** (`bungalow:config`), under
the plugin's name, and read them at run time. Declare them in a manifest, a JSON file beside
the library with the same name (`foo.dll` → `foo.json`):

```json
{
  "settings": [
    {"key": "url", "title": "Server URL", "description": "Where it listens",
     "type": "string", "default": "ws://127.0.0.1:8765"},
    {"key": "secret",  "title": "Client secret", "type": "secret"},
    {"key": "retries", "title": "Retries", "type": "int",  "default": 3},
    {"key": "loud",    "title": "Loud",    "type": "bool", "default": true}
  ]
}
```

`type` is `string` (the default), `secret`, `int` or `bool`; `default` is optional and is
dropped when it is not of that type. Entries with no key, a repeated key or an unknown type
are skipped. `secret` is a string the plugin treats as one; the settings view does not mask it
yet, and it is stored like the others.

The plugin reads the values through `IApplicationSettings`, which it gets with
`QueryInterface(IID_IApplicationSettings)` on the `IApplicationContext` it is given in
`OnActivate`. It may keep the object, and call it from any thread:

```cpp
ComPtr<IApplicationSettings> settings;
context->QueryInterface(IID_IApplicationSettings, reinterpret_cast<void**>(settings.put()));
// later, on any thread
std::string url = getString([&](IString** o) { return settings->GetString("url", o); });
int32_t retries = 0;
settings->GetInt("retries", &retries);
```

A host without app settings (or a plugin without a manifest) answers `kNoInterface`, so a
plugin should fall back to its defaults. Every call reads the current value, so what the user
saves applies the next time the plugin asks, with no restart. An unknown key or the wrong type
returns `kInvalidArg`; a setting with neither a value nor a default returns `kFalse`.

The values are kept in `settings.json` under `"apps"` → plugin id → key. `AppSettingsStore`
(`plugin/AppSettings.h`) reads and writes them, `PluginInfo::settings` lists what each loaded
plugin declares, and `PluginManager::setSettingsFile()` says where the file is.

## A plugin in its own repository

Nothing ties a plugin to this repository but the two headers in `bungalow/include/plugin`.
`bungalow-client-app-spotify` (a sibling checkout) is built on its own, with
`-DBUNGALOW_CLIENT_DIR=<this checkout>`, and its library and manifest are copied into
`<app>/Apps` or `~/Bungalow`. It plays Spotify tracks through a running Soloist instance and
looks `musik:` links up with the Spotify Web API; see its README.

## Writing a plugin in Python

The lightweight alternative: a plugin can be one `.py` file. Bungalow embeds a
Python interpreter (pybind11; `BUNGALOW_ENABLE_PYTHON`, on by default), so
nothing has to be compiled or installed.

```python
import bungalow

ID, NAME, VERSION = "com.acme.stream", "Acme", "1.0.0"   # optional

class Acme(bungalow.Service):
    id, name = "acme.stream", "Acme Stream"

    def login(self, done):                       # has accounts
        done.success(bungalow.Session("u1", "Me", {"token": "…"}))

    def lookup(self, isrc):                      # plays music
        return bungalow.Track("acme:track:1", "Song", "Artist")

    def accepts_uri(self, uri): return uri.startswith("acme:")
    def load_uri(self, uri): self.playback.state(bungalow.LOADING)
    def play(self): self.playback.state(bungalow.PLAYING)

def activate(context):
    context.register_service(Acme())
```

A plugin is a `.py` file or a package folder (with an `__init__.py`, so it can
ship helper modules) directly inside `<app>/Apps` or `~/Bungalow`. Names
starting with `_` or `.` are skipped. `bungalow/examples/plugin/sample_plugin.py`
is a complete one.

| Module level | |
|--------------|---|
| `activate(context)` | required; call `context.register_service(service)`. `context.id` is the plugin id |
| `deactivate()` | optional |
| `ID`, `NAME`, `VERSION` | optional; the id defaults to `py.<file name>` |

`bungalow.Service` has a default for every method. What a subclass overrides
decides what the service can do:

| Override | The service… |
|----------|--------------|
| `login(done)`; optionally `logout()`, `is_logged_in()`, `session()` | has accounts. Call `done.success(bungalow.Session(user_id, user_name, data))` or `done.error(message)`, at once or later, from any thread. `data` is anything `json.dumps` takes and is encrypted by the host |
| `load_uri(uri)`, `accepts_uri(uri)`, `play()`, `pause()`, `stop()`, `seek(ms)`, `position_ms()`, `duration_ms()` | plays media. Report through `self.playback`: `state(bungalow.PLAYING)`, `position(ms, duration_ms)`, `track(title, artist, album)`, `error(message)`, `completed()` |
| `lookup(isrc)`, `lookup_by_title_artist(title, artist)` (with `load_uri`) | resolves music. Return a `bungalow.Track(uri, title, artist)`, just a URI, or `None` |
| `on_create()`, `on_start()`, `on_stop()`, `on_destroy()` | follows the service lifecycle |

Class attributes `id` (required), `name` and `icon` identify it.

Under the hood `PythonHost` wraps the module as a `com::IApplication` and each
service as a `com::IService`, so Python plugins go through the same
`PluginManager` and adapters as C++ ones. An exception raised by a plugin is
written to stderr and treated as a failed call; it never reaches the host.

The interpreter is isolated: it ignores environment variables and any Python
installed on the machine, and sees only the standard library shipped in
`<app>/python/Lib` (plus `Lib/site-packages` there, for extra packages). On
Windows Python itself is `python314.dll` next to the executable, and the
compiled standard modules (`socket`, `ssl`, `sqlite3`, …) are in
`<app>/python/DLLs`.

## Music catalogues

Any number of services can be a music catalogue; the built-in MusicBrainz
service is one. Each gets Artists, Releases and Recordings pages under
**Catalogs** in the sidebar, and its artists and releases show in the global
search. A catalogue doesn't have to play anything, and a service can be a
catalogue and a player at once.

In C++, implement `ICatalogueService` beside `IService`. Each method adds what
it finds to the `ICatalogueResults` it is given:

```cpp
class MyCatalogue : public ComObject<IService, ICatalogueService> {
    Result BUNGALOW_CALL SearchArtists(const char* query, ICatalogueResults* results) override {
        if (offline()) {
            results->SetError("Acme is offline");     // shown to the user
            return kFail;
        }
        return results->AddArtist("a1", "", "Artist"); // id, ISNI, name
    }
    Result BUNGALOW_CALL SearchReleases(const char*, ICatalogueResults*) override { return kNotImpl; }
    …
};
```

Return `kOk` also when nothing was found, and `kNotImpl` for what the
catalogue can't do.

In Python, override any of these on a `bungalow.Service`:

| Method | Returns |
|--------|---------|
| `search_artists(query)`, `search_releases(query)`, `search_recordings(query)` | a list |
| `artist_by_isni(isni)`, `release_by_upc(upc)`, `recording_by_isrc(isrc)` | one entry or `None` |
| `releases_by_artist(artist_id, offset, limit)` | a list of releases |
| `recordings_by_release(release_id, offset, limit)` | a list of recordings |

The entries are `bungalow.Artist(id, name, isni="")`,
`bungalow.Release(id, title, artist="", release_date="", upc="", cover_art_uri="")`
and `bungalow.Recording(id, title, artist="", isrc="", duration_ms=0, artists=())`.
`id` is the catalogue's own, and is what the two browse methods are given.
Raise an exception when the catalogue can't be asked; its message is shown to
the user.

```python
class Acme(bungalow.Service):
    id, name = "acme.catalogue", "Acme"

    def search_artists(self, query):
        return [bungalow.Artist("a1", "Artist")]
```

Complete ones are in `bungalow/examples/plugin/catalogue/`
(`SampleCatalogue.cpp` and `sample_catalogue.py`).

## Playlists

A service can host playlists: the playlist view opens them, the sidebar lists
them, and every edit is sent to the service as a list of changes. See
[Playlists](./playlists.md) for the model. A service that keeps a history
(event sourcing, like git) also gets the history view, forks and merge
requests.

In C++, implement `IPlaylistService` beside `IService`. Playlists, changes and
revisions cross the boundary as JSON, in the forms documented in
`BungalowPlugin.h`:

```
Playlist  {"uri", "name", "description", "owner", "revision", "items": [Item...]}
Item      {"uri", "title", "creator", "durationMs"}            only "uri" is required
Change    {"op": "rename", "name"} | {"op": "describe", "description"}
          | {"op": "insert", "position", "items": [Item...]}
          | {"op": "remove", "position", "count", "items"?}
          | {"op": "move", "position", "count", "destination", "items"?}
Revision  {"id", "parents": [id...], "author", "timestamp", "message", "changes": [Change...]}
```

```cpp
class MyPlaylists : public ComObject<IService, IPlaylistService> {
    Result BUNGALOW_CALL MatchUri(const char* uri, int32_t* out) override {
        *out = std::strncmp(uri, "acme:playlist:", 14) == 0 ? 5 : 0;
        return kOk;
    }
    Result BUNGALOW_CALL GetFeatures(uint32_t* out) override { *out = kPlaylistCreates; return kOk; }
    Result BUNGALOW_CALL GetPlaylist(const char* uri, IString** outJson, IString**) override {
        return returnString(load(uri), outJson);   // the Playlist as JSON; *outJson = nullptr for none
    }
    Result BUNGALOW_CALL ApplyChanges(const char* uri, const char* changesJson, const char* message,
                                      IString** outRevision, IString** outError) override {
        if (!fits(uri, changesJson)) {
            returnString("The playlist has changed", outError);   // shown to the user
            return kFail;
        }
        …
    }
    Result BUNGALOW_CALL GetHead(const char*, IString**, IString**) override { return kNotImpl; }
    …
};
```

Return `kNotImpl` for what the service can't do. Put a message for the user in
`outError` when a call fails. `GetPermissions` returns `kPlaylistRead`,
`kPlaylistWrite`, … flags, and `GetFeatures` returns `kPlaylistCreates`,
`kPlaylistVersioned`, `kPlaylistForks` and `kPlaylistMergeRequests`.

In Python, override `match_playlist(uri)` and the methods the service supports:

| Method | Returns |
|--------|---------|
| `match_playlist(uri)` | 0 for a URI it doesn't host; higher outranks other services |
| `playlists()`, `playlist(uri)` | the user's own `bungalow.Playlist`s; one, or `None` |
| `permissions(uri)` | `bungalow.READ \| WRITE \| DELETE \| SHARE \| FORK` |
| `create_playlist(name)`, `delete_playlist(uri)` | the new URI; nothing |
| `apply_changes(uri, changes, message)` | the new revision id, or `None` |
| `head(uri)`, `revisions(uri, since, limit)`, `snapshot(uri, revision)` | a revision id; `bungalow.Revision`s, newest first; a `Playlist` or `None` |
| `receive_revisions(uri, revisions)` | the new head |
| `sync(uri)`, `fork(uri)`, `request_merge(uri, title, body)` | whether it changed; the fork's URI; a URL |

`changes` are `bungalow.Change`s (`Change.insert(position, items)`,
`Change.remove(position, count)`, …), and `change.apply(playlist)` applies one,
raising `ValueError` when it doesn't fit. Features follow from what the class
overrides: `create_playlist` makes it create playlists, `head`/`revisions`/
`snapshot` make it versioned, `fork` and `request_merge` add those. Raise an
exception to report a failure, and its message is shown to the user.

`bungalow/examples/plugin/playlists/sample_playlists.py` is a complete,
event-sourced one: a playlist is its list of revisions, replayed.

## Threading

- The host calls `IApplication`, lifecycle, sign-in and playback methods on
  its UI thread.
- `IMusicService` lookups and `ICatalogueService` calls (the catalogue methods
  in Python) run on background threads, may block, and must be thread-safe.
  All catalogues are asked from one thread, so a slow one delays the others.
- `IPlaylistService` reads, permissions and edits run on the UI thread, so
  keep them quick. `Sync`, `Fork` and `RequestMerge` run on the playlist
  thread and may block on the network, as does `CreatePlaylist` for a
  versioned service.
- A plugin may call `ILoginCallback` and `IPlaybackListener` from any thread.
  The host moves them to the UI thread, and drops playback events that arrive
  after the service was removed.

## In the host

`PluginManager` loads each library, asks it for its `IApplication` and calls
`OnActivate` with a recording context. Every `IService` registered there is
wrapped by `wrapService()` (`ComServiceAdapter.h`) into a native `Service`,
`MediaService` or `MusicService` (also a `MusicCatalogueService` and a
`PlaylistService` when it is one) and added to the `ServiceManager`, so the
`PlaybackCoordinator` and the accounts view at `bungalow:accounts` treat it
like a built-in one. A plugin cannot take the id of a service that already
exists.

`setEnabled(id, false)` unregisters exactly the services the plugin added,
forgets their accounts and calls `OnDeactivate`. Libraries are unloaded when
the manager is destroyed, after every plugin object has been released.

Session data a plugin returns from `ISession::GetData` is encrypted by the
host as soon as it arrives (see `SPSession`).

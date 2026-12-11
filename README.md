# Bungalow Client

BungalowClient is a C++ music and media manager app intended for creators to locally manage their creativity.

It is based on Concept and Aspects of concepts, for listening and production of music, games etc.

The technical decisions and architecture takes inspiration from the early Spotify clients with an own C++ based desktop app.

It uses an own written GUI framework called **Space** which is a lightweight abstract GUI framework that aims to create an alternate protocol for serving content over the internet

## Documentation

The project site is at https://drsounds.github.io/bungalow-client/ and the
documentation is at https://drsounds.github.io/bungalow-client/docs/. Its
source is in [`docs/`](docs/); run `npm install && npm start` there to preview
it locally.

## Music catalogues

The **Catalogs** section of the sidebar browses online music catalogues.
[MusicBrainz](https://musicbrainz.org/) is built in, and C++ and Python plugins
can add more.

* Each catalogue has Artists, Releases and Recordings pages. **Search...** on a
  page searches it; opening an artist lists their releases, and opening a
  release lists its recordings. A page shows at most 25 search results, or 100
  entries when listing an artist's releases or a release's recordings.
* The global search also lists artists and releases from the catalogues. They
  are fetched in the background and appear when the answers arrive.
* Right-click a recording to save it to the library, with its artists, or to
  remove it again. Removing keeps the recording and its track in the library.
* A recording plays if the library has a file for it, or if an installed music
  service can resolve its ISRC. Otherwise it is greyed out.
* MusicBrainz asks clients for a way to contact them. You can enter an e-mail
  address or URL in Settings under **MusicBrainz Contact**; it is empty by
  default. Requests are at least a second apart, and one that a busy server
  turns away is tried twice more.

Every installed catalogue gets the same pages and search hits. To write one,
see [Music catalogues in the plugin docs](docs/docs/architecture/plugins.md#music-catalogues)
and the samples in
[`bungalow/examples/plugin/catalogue`](bungalow/examples/plugin/catalogue).
Built-in ones implement
[`MusicCatalogueService.h`](bungalow/include/service/MusicCatalogueService.h)
directly.

HTTP requests use WinHTTP on Windows and need the `curl` command elsewhere.

## YouTube

On builds with CEF (see below), tracks can be streamed from YouTube. The video
plays in the Now Playing area at the bottom of the sidebar, below the track
title.

* YouTube has no ISRC lookup, so it is searched for the artist and title. The
  "Play with..." chooser lists the top five videos; "Always play with" remembers
  the one you picked.
* Because any titled track can be searched for, recordings with an ISRC but no
  local file are no longer greyed out, and resolving a track sends its artist and title to
  YouTube.
* Searches read YouTube's public results page. You can enter a YouTube Data API
  key in Settings under **YouTube Data API Key** to use the API instead.
* The search view lists up to eight videos for a query, under **Videos**.
  Double-click one to play it.
* `bungalow:youtube:<video id>` plays a particular video.

## Building

Required libraries:

* nlohmann-json
* Lua
* libpng
* Expat
* wxWidgets with the WebView component enabled (for the wxWidgets backend)

On Windows, the wxWidgets WebView backend also requires the Microsoft Edge
WebView2 Runtime to be installed.

The default UI backend is wxWidgets. On Windows, select `win32` or `wtl` with
`-DBUNGALOW_UI_BACKEND=win32` or `-DBUNGALOW_UI_BACKEND=wtl`. The WTL backend
also requires the WTL headers, supplied with `-DWTL_INCLUDE_DIR=<path>`.

```bash
cmake .
make
```

### Faster rebuilds

Space (`space/`, with `elua/` linked in statically), swimming (`swimming/`) and
the Windows platform layer (the parts of `windows/` that do not depend on the
client) are libraries of their own, built once and shared by the client, the
`swimming` viewer and the tests. On the `win32` and `wtl` backends they are
DLLs next to the executables (`space.dll`, `swimming-*.dll`,
`bungalow-win32.dll`): a change in one of them relinks only that DLL, and a
change in the client leaves them alone. `-DBUNGALOW_SHARED_LIBS=OFF` builds
them as static libraries instead (always the case on the wxWidgets backend).
Static data of Space that code outside the DLL uses must be declared with
`SPACE_DATA` (see `space/include/SpaceExport.h`), or linking fails with an
unresolved external.

When [ccache](https://ccache.dev) (or sccache) is on the `PATH`, every compile
goes through it (`-DBUNGALOW_USE_CCACHE=OFF` turns this off). With MSVC the
debug information is then embedded in the objects (`/Z7`) rather than written
to a shared PDB, which ccache cannot cache. On Windows: `winget install Ccache.Ccache`.

### HTML5 apps (Chromium Embedded Framework)

On the WTL backend, `-DBUNGALOW_ENABLE_CEF=ON` (on in the `ninja` preset)
runs local HTML5 app bundles in Chromium Embedded Framework. CEF comes from the
overlay port in `ports/cef`, which vcpkg installs into `vcpkg_installed/`:
the prebuilt CEF 151 binary distribution plus a locally built
`libcef_dll_wrapper`. The CEF runtime files are copied next to the executable
after each build.

An app is a folder in `Apps/` (or `~/Bungalow`, `~/Bungalow/Apps`, `~/Documents/Bungalow`, `~/Documents/Bungalow/Apps`)
with a `manifest.json` and an `index.html`:

```json
{
    "BundleType": "Application",
    "BundleIdentifier": "myapp",
    "AppName": { "en": "My App" },
    "AllowedHosts": ["api.example.com"]
}
```

* `bungalow:app:myapp:a:b` opens the app at the route `/a/b`. Each app runs in
  its own browser, with isolated storage, which is kept alive while you switch
  views.
* Files are served from `sp://myapp/...`. A missing extensionless path serves
  `index.html`, so single-page apps can use client-side routes.
* An app can only load its own `sp://` files, `data:`/`blob:` URLs, `bungalow.se`
  and the https hosts in `AllowedHosts`. You are asked to accept each of those
  hosts once.
* Navigating to another route of a running app calls `window.navigate(path)`.
  A default that uses `history.pushState` is provided; apps may define their
  own. Route changes made by the app appear in the back/forward history.
* `window.bungalow.navigate(uri)` opens a `bungalow:` URI in the client.
* Theme colors are exposed as `--sp-bg-color`, `--sp-fg-color` and
  `--sp-color-scheme` CSS variables.
* In developer mode the app bar has a DevTools button.

### React apps without a browser (swimming)

`-DBUNGALOW_ENABLE_SWIMMING=ON` (the default) builds the [swimming](swimming/)
library, which runs React (TSX) apps natively on every backend: QuickJS runs
the JavaScript, Yoga lays out the elements and Space draws them. It needs the
`quickjs-ng` and `yoga` packages, which the `swimming` vcpkg feature installs.

An app with `"AppType": "Swimming"` in its manifest is a Vite bundle built with
`vite-plugin-swimming`; `"Main"` names its entry (default `dist/bundle.js`, or
an `.html` file whose classic scripts are run). `bungalow:app:myapp:a:b`
replaces the app's polyfilled history entry with `/a/b` and fires `popstate`,
so React Router follows it. See [Apps/swimmingtest](Apps/swimmingtest/).

The build also makes a `swimming` viewer for the selected backend, which runs
one app in a window, or renders one frame to a PNG with `--out`:

```bash
swimming Apps/swimmingtest/dist/bundle.js --width 500 --height 300
swimming Apps/swimmingtest/dist/bundle.js --out frame.png
```

## Usage

TBA

## License

MIT

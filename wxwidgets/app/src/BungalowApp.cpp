//
// Created by Alexander Forselius on 2025-12-03.
//

#include "app/playlist/PlaylistServices.h"
#include "BungalowApp.h"
#include "app/musicbrainz/MusicBrainzService.h"
#include "PlayContext.h"
#include "SPElement.h"
#include "Database.h"
#include "service/LocalMediaService.h"
#include "models/SPPlayable.h"
#include "models/SPPlayableTrack.h"
#include "models/SPTrack.h"
#include "models/SPRecording.h"
#include "models/SPRecordingArtist.h"
#include "models/SPArtist.h"
#include "models/SPRelease.h"
#include "models/SPDBConnection.h"
#include "SPPlaybackEventArgs.h"

#include "SPColor.h"
#include "ui/MainWindow.h"
#include "SPMessageType.h"
#include "SPWindowElement.h"
#include "SPSkin.h"
#include "SpaceFrame.h"
#include "SiteView.h"
#include "Space.h"
#include "SpaceWidget.h"
#include "SPClassicSkin.h"
#include "SPModernSkin.h"
#include "SPFrutigerAeroSkin.h"
#include "WxWidgetsGraphicsContext.h"
#include "ConfigView.h"
#include "PlatformUi.h"
#include "SPAppManager.h"
#include "SPDropdownElement.h"
#include "SPUriStore.h"
#include "EntityResolvers.h"
#ifdef BUNGALOW_SWIMMING
#include "SwimmingScheduler.h"
#endif

#include <nlohmann/json.hpp>
#include <cstdint>

#include <fstream>
#include <sstream>
#include <wx/stdpaths.h>
#include <wx/filename.h>

#include "SPTimer.h"

#include <wx/timer.h>

namespace {
// SPTimer for wxWidgets: a one-shot wxTimer per pending task, which deletes
// itself once it has run.
class OneShotTimer : public wxTimer {
public:
    explicit OneShotTimer(std::function<void()> task) : m_task(std::move(task)) {}
    void Notify() override {
        auto task = std::move(m_task);
        delete this;
        task();
    }

private:
    std::function<void()> m_task;
};

void installTimerScheduler() {
    space::timer::setScheduler([](int delayMs, std::function<void()> task) {
        (new OneShotTimer(std::move(task)))->StartOnce(delayMs);
    });
}
} // namespace

wxIMPLEMENT_APP(BungalowApp);

// ── Position-timer event table ────────────────────────────────────────────────
static const int ID_POSITION_TIMER = wxNewId();

wxBEGIN_EVENT_TABLE(BungalowApp, wxApp)
    EVT_TIMER(ID_POSITION_TIMER, BungalowApp::onPositionTimer)
wxEND_EVENT_TABLE()

using space::service::MediaService;
using space::service::PlaybackCoordinator;
using space::service::PlayRequest;
using space::service::ServiceMatch;

// The "Play with…" chooser: a popup menu listing every match, once to play it
// now and once to always play the track with it.
static std::optional<PlaybackCoordinator::Choice>
chooseServiceMatch(const PlayRequest&, const std::vector<ServiceMatch>& matches) {
    const int count = static_cast<int>(matches.size());
    space::platform::MenuItems items;
    for (int i = 0; i < count; ++i)
        items.emplace_back(i + 1, "Play with " + matches[i].label()); // id 0 is the separator
    items.emplace_back(0, "");
    for (int i = 0; i < count; ++i)
        items.emplace_back(count + i + 1, "Always play with " + matches[i].label());

    const int id = space::platform::showPopupMenu(items);
    if (id <= 0) return std::nullopt;
    if (id <= count) return PlaybackCoordinator::Choice{static_cast<std::size_t>(id - 1), false};
    return PlaybackCoordinator::Choice{static_cast<std::size_t>(id - count - 1), true};
}

// ── Initialisation ────────────────────────────────────────────────────────────

bool BungalowApp::OnInit(){
    if( !wxApp::OnInit() )
        return false;
    space::SPApplicationContext::setCurrent(this);

    // Route XUL load failures to the global info banner
    space::SPElement::s_xulErrorHandler = [this](const std::string& msg) {
        showError(msg);
    };
    // Dropdowns open as native popup menus
    space::SPDropdownElement::s_showMenu = [](const std::vector<std::string>& labels) {
        space::platform::MenuItems items;
        for (size_t i = 0; i < labels.size(); ++i)
            items.emplace_back(static_cast<int>(i) + 1, labels[i]); // id 0 means "dismissed"
        const int id = space::platform::showPopupMenu(items);
        return id > 0 ? id - 1 : -1;
    };
#ifdef BUNGALOW_SWIMMING
    // Swimming apps' JS timers and repaints
    space::platform::wxwidgets::installSwimmingScheduler();
#endif
    // Delayed tasks of the UI, such as the info bar's flash
    installTimerScheduler();

    // Resolve the resources/ directory: it sits next to the executable, or
    // one level up when the binary lives in a build subdirectory.
    wxFileName exe(wxStandardPaths::Get().GetExecutablePath());
    wxFileName resourcesDir;
    resourcesDir.AssignDir(exe.GetPath() + "/resources");
    resourcesDir.Normalize(wxPATH_NORM_ALL);
    if (!resourcesDir.DirExists()) {
        resourcesDir.AssignDir(exe.GetPath() + "/../resources");
        resourcesDir.Normalize(wxPATH_NORM_ALL);
    }

    // Set CWD to the resources parent so relative XUL paths work from anywhere.
    wxSetWorkingDirectory(resourcesDir.GetPathWithSep() + "..");

    // Discover app bundles (Apps/, ~/Bungalow[/Apps], ~/Documents/Bungalow[/Apps])
    // before creating the skin, which may come from one of them.
    auto& apps = space::SPAppManager::instance();
    apps.addDefaultSearchPaths(std::string(wxGetCwd().ToUTF8()), space::platform::homeDir(),
                               space::platform::documentsDir());
    apps.scan();

    // Open (or create) the local SQLite database next to the resources directory.
    m_databasePath = resourcesDir.GetPath().ToStdString() + "/bungalow.db";
    m_database = std::make_unique<Database>(m_databasePath);
    m_downloadManager = std::make_unique<DownloadManager>(m_database->handle());

    // Services, selected by capability; each track is resolved to one at play
    // time. Their lookups run on the worker and report back on the UI thread.
    m_services.registerService(std::make_unique<space::service::LocalMediaService>(m_databasePath));
    m_services.registerService(std::make_unique<space::app::musicbrainz::MusicBrainzService>(
        space::views::ConfigView::getMusicBrainzContact()));
    m_services.startAll();
    m_worker = std::make_unique<space::service::BackgroundWorker>();
    m_catalogueWorker = std::make_unique<space::service::BackgroundWorker>();
    m_playlistWorker = std::make_unique<space::service::BackgroundWorker>();
    const space::service::Executor ui = [this](std::function<void()> task) {
        CallAfter(std::move(task)); // thread-safe
    };
    m_uiExecutor = ui;
    // Playlists: the user's local ones and git repositories, before the
    // plugins so theirs come after.
    space::app::registerPlaylistServices(m_services, *m_database, m_playlistWorker->executor(), ui);
    // Plugins: libraries beside the application and ones the user installed.
    // Their services join the built-in ones and are started right away.
    m_plugins = std::make_unique<space::plugin::PluginManager>(m_services, ui);
    m_plugins->setSettingsFile(space::views::ConfigView::getSettingsPath());
    m_plugins->loadDirectory(std::filesystem::path(std::filesystem::path(std::string(wxGetCwd().ToUTF8()))) / "Apps", space::plugin::PluginSource::AppDir);
    m_plugins->loadDirectory(std::filesystem::path(space::platform::homeDir()) / "Bungalow",
                             space::plugin::PluginSource::External);
    // The same folders may hold plugins written in Python (*.py, packages).
    m_python = space::plugin::PythonHost::create(std::filesystem::path(std::string(exe.GetPath().ToUTF8())) / "python");
    if (m_python) {
        m_python->loadDirectory(std::filesystem::path(std::filesystem::path(std::string(wxGetCwd().ToUTF8()))) / "Apps", *m_plugins,
                                space::plugin::PluginSource::AppDir);
        m_python->loadDirectory(std::filesystem::path(space::platform::homeDir()) / "Bungalow", *m_plugins,
                                space::plugin::PluginSource::External);
    }
    m_resolutionStore = std::make_unique<space::service::ResolutionStore>(m_database->handle());
    m_coordinator = std::make_unique<PlaybackCoordinator>(m_services, m_resolutionStore.get());
    m_coordinator->setExecutors(m_worker->executor(), ui);
    m_coordinator->setChooser(chooseServiceMatch);
    m_availability = std::make_shared<space::service::AvailabilityResolver>(m_services, m_worker->executor(), ui);

    // Global URI entity store: views render the JSON-cached entity at once
    // and update when the resolver delivers fresh data.
    auto& uriStore = space::SPUriStore::instance();
    uriStore.setPersistenceDirectory(space::platform::userDataDir() + "/cache/uris");
    uriStore.setScheduler([this](std::function<void()> task) { this->CallAfter(task); });
    space::registerEntityResolvers(uriStore, *m_database);

    this->m_space = new space::Space();
    this->m_frame = new SpaceFrame(this, this->m_space);
    space::platform::wxwidgets::WxWidgetsGraphicsContext *gc = new space::platform::wxwidgets::WxWidgetsGraphicsContext(this->m_frame);
    this->m_space->setGraphicsContext(gc);
    gc->setWidget(this->m_frame->getSpaceWidget());
    space::SPSkin *skin = new space::SPClassicSkin();
    this->m_windowElement = new space::SPWindowElement(this->m_space, skin);
    this->m_windowElement->setColorScheme(SP_COLOR_SCHEME_LIGHT);
    this->m_frame->setWindowElement(this->m_windowElement);
    this->m_frame->setSpace(m_space);
    this->m_windowElement->setSpace(m_space);
    this->m_space->addWindow(this->m_windowElement);
    this->m_main = new space::ui::MainWindow(this->m_windowElement);
    this->m_main->setId("main");

    space::SPColor tintColor(100, 127, 255, 127);
    short colorScheme          = SP_COLOR_SCHEME_DARK;
    bool  glossy               = false;
    std::string skinType       = "frutigeraero.skin";    // default on first run
    bool  fullWidthAddressBar  = true;
    float aeroHue              = 200.0f;
    float aeroSaturation       = 0.0f;
    float aeroLightness        = 0.50f;
    int   aeroHeaderStyle      = static_cast<int>(space::kAeroHeaderGlossy);
    int   buttonStyle          = static_cast<int>(space::kButtonAqua);
    {
        std::ifstream settingsFile(space::views::ConfigView::getSettingsPath());
        if (settingsFile.is_open()) {
            std::ostringstream ss;
            ss << settingsFile.rdbuf();
            try {
                nlohmann::json obj = nlohmann::json::parse(ss.str());
                if (obj.contains("tintColor")) {
                    string hexColor = obj.at("tintColor").get<string>();
                    tintColor = space::SPColor(hexColor);
                }
                if (obj.contains("colorScheme"))
                    colorScheme = static_cast<short>(obj.at("colorScheme").get<std::int64_t>());
                if (obj.contains("glossy"))
                    glossy = obj.at("glossy").get<bool>();
                if (obj.contains("developerMode"))
                    m_developerMode = obj.at("developerMode").get<bool>();
                if (obj.contains("skinType"))
                    skinType = obj.at("skinType").get<string>();
                if (obj.contains("fullWidthAddressBar"))
                    fullWidthAddressBar = obj.at("fullWidthAddressBar").get<bool>();
                if (obj.contains("aeroHue"))
                    aeroHue = static_cast<float>(obj.at("aeroHue").get<double>());
                if (obj.contains("aeroSaturation"))
                    aeroSaturation = static_cast<float>(obj.at("aeroSaturation").get<double>());
                if (obj.contains("aeroLightness"))
                    aeroLightness = static_cast<float>(obj.at("aeroLightness").get<double>());
                if (obj.contains("aeroHeaderStyle"))
                    aeroHeaderStyle = static_cast<int>(obj.at("aeroHeaderStyle").get<std::int64_t>());
                if (obj.contains("buttonStyle"))
                    buttonStyle = static_cast<int>(obj.at("buttonStyle").get<std::int64_t>());
            } catch (...) {}
        }
    }

    // Swap to the correct skin now that we know which type to use.
    space::SPSkin* activeSkin = nullptr;
    if (skinType == "frutiger-aero") {
        auto* aero = new space::SPFrutigerAeroSkin();
        aero->setHue(aeroHue);
        aero->setSaturation(aeroSaturation);
        aero->setLightness(aeroLightness);
        aero->setHeaderStyle(static_cast<space::AeroHeaderStyle>(aeroHeaderStyle));
        aero->setGlossy(glossy);
        aero->setButtonStyle(static_cast<space::SPButtonStyle>(buttonStyle));
        activeSkin = aero;
    } else if (skinType == "classic") {
        activeSkin = new space::SPClassicSkin();
        activeSkin->setGlossy(glossy);
        activeSkin->setButtonStyle(static_cast<space::SPButtonStyle>(buttonStyle));
    } else {
        // "modern" is the procedural skin; anything else is a skin.xml bundle,
        // falling back to the procedural skin if the bundle is missing.
        if (skinType != "modern")
            activeSkin = space::SPAppManager::instance().createSkin(skinType);
        if (!activeSkin) activeSkin = new space::SPModernSkin();
        activeSkin->setGlossy(glossy);
        activeSkin->setButtonStyle(static_cast<space::SPButtonStyle>(buttonStyle));
    }
    // The HSL sliders tint every skin, including the skin.xml sprites.
    activeSkin->setHue(aeroHue);
    activeSkin->setSaturation(aeroSaturation);
    activeSkin->setLightness(aeroLightness);
    this->m_windowElement->setSkin(activeSkin);

    this->m_windowElement->setColorScheme(colorScheme);
    if (skinType == "classic")
        this->m_windowElement->setTintColor(space::SPColor(tintColor));
    else
        this->m_windowElement->setTintColor(space::SPColor::fromHSL(aeroHue, aeroSaturation, aeroLightness));
    this->m_main->setFullWidthAddressBar(fullWidthAddressBar);
    this->m_windowElement->appendChild(this->m_main);
    this->m_windowElement->pack();
    this->m_frame->applyDeveloperMode(m_developerMode);
    this->m_frame->Show(true);
    this->m_frame->getSpaceWidget()->Show();

    SetTopWindow(this->m_frame);

    // Initialise the position timer (owned by this wxEvtHandler)
    m_positionTimer.SetOwner(this, ID_POSITION_TIMER);

    return true;
}

int BungalowApp::OnExit() {
    if (space::SPApplicationContext::current() == this)
        space::SPApplicationContext::setCurrent(nullptr);
    stopCurrentPlayback();
    // Nothing may post to the worker once it is gone, and the services must
    // outlive the lookups it is running.
    m_coordinator.reset();
    m_availability.reset();
    m_worker.reset();
    m_catalogueWorker.reset();
    m_playlistWorker.reset();
    // Unregisters the plugins' services and unloads their libraries.
    m_plugins.reset();
    m_python.reset();
    m_services.shutdownAll();
    m_resolutionStore.reset();
    m_queueEntries.clear();
    m_queueIndex = -1;
    return wxApp::OnExit();
}

/// The entry's own URI, which views compare their rows against, even when the
/// entry resolved to another service.
std::string BungalowApp::currentPlayableUri() const {
    if (!m_hasCurrent || m_queueIndex < 0 || m_queueIndex >= static_cast<int>(m_queueEntries.size()))
        return {};
    return m_queueEntries[m_queueIndex].uri;
}

// ── Services ──────────────────────────────────────────────────────────────────

MediaService* BungalowApp::getActiveService() const {
    return m_coordinator ? m_coordinator->getActiveService() : nullptr;
}

// ── Navigation ────────────────────────────────────────────────────────────────

void BungalowApp::navigate(const std::string& uri) {
    if (m_main) m_main->navigate(uri);
}

void BungalowApp::showError(const std::string& msg) {
    if (m_main) m_main->showMessage(space::Error, msg);
}

// ── Helpers ───────────────────────────────────────────────────────────────────

/// Extract the filename stem from a URI/file-path, e.g. "/a/b/track.mp3" → "track".
static std::string uriBasename(const std::string& uri) {
    const auto slash = uri.find_last_of("/\\");
    std::string name = (slash == std::string::npos) ? uri : uri.substr(slash + 1);
    const auto dot = name.rfind('.');
    if (dot != std::string::npos) name = name.substr(0, dot);
    return name;
}

/// The entry's title, or its file name when it has none.
static std::string entryTitle(const PlayQueueEntry& entry) {
    return entry.displayTitle.empty() ? uriBasename(entry.uri) : entry.displayTitle;
}

// bungalow:track:<id> names a track of the library.
static bool parseTrackUri(const std::string& uri, int64_t& trackId) {
    static const std::string kPrefix = "bungalow:track:";
    if (uri.rfind(kPrefix, 0) != 0) return false;
    const std::string id = uri.substr(kPrefix.size());
    if (id.empty() || id.size() > 18) return false;
    for (char c : id)
        if (c < '0' || c > '9') return false;
    trackId = std::stoll(id);
    return true;
}

// ── Playback ──────────────────────────────────────────────────────────────────

void BungalowApp::stopCurrentPlayback() {
    m_positionTimer.Stop();
    if (m_coordinator) m_coordinator->cancelPending();
    if (m_hasCurrent) {
        if (MediaService* svc = getActiveService())
            svc->stop();
    }
    m_hasCurrent = false;
    m_isPlaying  = false;
    m_positionMs = 0;
}

bool BungalowApp::canResolve(const PlayQueueEntry& entry) const {
    if (!m_coordinator) return false;
    if (!entry.uri.empty() && m_coordinator->serviceForUri(entry.uri)) return true;
    if (!entry.isrc.empty()) return true;
    // No identifier: the services are asked by title and artist.
    return entry.uri.empty() && !entry.displayTitle.empty();
}

void BungalowApp::playContext(PlayContext ctx) {
    stopCurrentPlayback();

    // Entries nothing could play are greyed out and skipped
    for (auto& entry : ctx.entries) {
        if (entry.playable && !canResolve(entry))
            entry.playable = false;
    }
    m_queueEntries = std::move(ctx.entries);
    m_queueIndex   = -1;

    // Notify the play queue panel that the full list has changed
    m_playbackEvents.dispatchEvent("queue:changed", nullptr, nullptr);

    // Start playing at the requested index (skips forward past unplayable)
    playFromIndex(static_cast<int>(ctx.startIndex), ctx.chooseService);
}

void BungalowApp::playFromIndex(int idx, bool chooseService) {
    const int size = static_cast<int>(m_queueEntries.size());

    // Advance past any unplayable entries
    while (idx < size && !m_queueEntries[idx].playable)
        ++idx;

    if (idx >= size || !m_coordinator) {
        // Nothing playable from here — stay stopped
        m_isPlaying = false;
        dispatchPlaybackChanged();
        return;
    }

    m_queueIndex = idx;
    const PlayQueueEntry& entry = m_queueEntries[idx];

    PlayRequest request;
    request.trackId     = entry.trackId;
    request.isrc        = entry.isrc;
    request.title       = entryTitle(entry);
    request.artist      = entry.displayArtist;
    request.fallbackUri = entry.uri;

    // A version the user picked in a row's expanded area plays on its own service.
    if (!entry.serviceId.empty()) {
        if (auto* service = m_coordinator->musicService(entry.serviceId)) {
            onResolved(idx, m_coordinator->playOn(*service, request));
            return;
        }
    }

    // Resolution finishes later, on the UI thread, unless a pick is remembered.
    m_coordinator->resolveAndPlay(request, chooseService,
                                  [this, idx](const PlaybackCoordinator::Result& result) { onResolved(idx, result); });
}

void BungalowApp::onResolved(int idx, const PlaybackCoordinator::Result& result) {
    // A newer play replaced this one; it reports for itself.
    if (result.status == PlaybackCoordinator::Status::Superseded) return;
    if (idx != m_queueIndex || idx < 0 || idx >= static_cast<int>(m_queueEntries.size())) return;

    const PlayQueueEntry& entry = m_queueEntries[idx];
    const std::string title = entryTitle(entry);
    if (!result.played()) {
        m_hasCurrent = false;
        m_isPlaying  = false;
        if (result.status == PlaybackCoordinator::Status::NotFound)
            showError("No installed service can play \"" + title + "\".");
        else if (result.status == PlaybackCoordinator::Status::Failed)
            showError("Couldn't play \"" + title + "\".");
        dispatchPlaybackChanged();
        return;
    }

    m_trackTitle   = title;
    m_artistName   = entry.displayArtist;
    m_coverArtPath = entry.coverArtPath;

    m_hasCurrent = true;
    m_isPlaying  = true;
    m_positionMs = 0;
    m_durationMs = result.service->getDurationMs();

    dispatchPlaybackChanged();
    m_positionTimer.Start(500);
}

void BungalowApp::playQueueAtIndex(int idx) {
    if (idx < 0 || idx >= static_cast<int>(m_queueEntries.size())) return;
    if (!m_queueEntries[idx].playable) return;

    stopCurrentPlayback();
    playFromIndex(idx);
}

// ── Compatibility wrappers (single-entry PlayContext) ─────────────────────────

void BungalowApp::playTrackId(int64_t trackId) {
    if (!m_database) return;
    SPDBConnection conn(*m_database);

    auto ptRows = SPPlayableTrack::findByTrack(conn, trackId);
    if (ptRows.empty()) { showError("An error occurred"); return; }

    auto playableOpt = SPPlayable::find(conn, ptRows.front().playableId);
    if (!playableOpt) { showError("An error occurred"); return; }

    std::string title, artist, coverArt;
    auto trackOpt = SPTrack::find(conn, trackId);
    if (trackOpt) {
        auto recOpt = SPRecording::find(conn, trackOpt->recordingId);
        if (recOpt) {
            title = recOpt->name;
            if (!recOpt->version.empty())
                title += " (" + recOpt->version + ")";
        }
        auto raRows = SPRecordingArtist::findByRecording(conn, trackOpt->recordingId);
        for (const auto& ra : raRows) {
            if (ra.isPrimaryArtist || artist.empty()) {
                auto artOpt = SPArtist::find(conn, ra.artistId);
                if (artOpt) artist = artOpt->name;
                if (ra.isPrimaryArtist) break;
            }
        }
        if (!trackOpt->releaseId.empty()) {
            auto relOpt = SPRelease::find(conn, trackOpt->releaseId);
            if (relOpt) coverArt = relOpt->coverArt;
        }
    }

    PlayQueueEntry e;
    e.displayTitle  = title;
    e.displayArtist = artist;
    e.coverArtPath  = coverArt;
    e.uri           = playableOpt->uri;
    e.playable      = true;
    e.trackId       = trackId;
    if (trackOpt) e.isrc = trackOpt->recordingId; // recordings are keyed by ISRC

    PlayContext ctx;
    ctx.entries.push_back(std::move(e));
    ctx.startIndex = 0;
    playContext(std::move(ctx));
}

void BungalowApp::playUri(const std::string& uri) {
    int64_t trackId = 0;
    if (parseTrackUri(uri, trackId)) {
        playTrackId(trackId);
        return;
    }

    PlayQueueEntry e;
    e.playable = true;
    if (auto request = PlaybackCoordinator::requestForContentUri(uri)) {
        // A recording, not a source: resolved across the music services.
        e.isrc         = request->isrc;
        e.displayTitle = request->isrc;
    } else {
        e.displayTitle = uriBasename(uri);
        e.uri          = uri;
    }

    PlayContext ctx;
    ctx.entries.push_back(std::move(e));
    ctx.startIndex = 0;
    playContext(std::move(ctx));
}

bool BungalowApp::canPlayUri(const std::string& uri) const {
    int64_t trackId = 0;
    return parseTrackUri(uri, trackId) || (m_coordinator && m_coordinator->canPlayUri(uri));
}

void BungalowApp::togglePlayPause() {
    if (!m_hasCurrent) return;

    m_isPlaying = !m_isPlaying;
    if (MediaService* svc = getActiveService()) {
        if (m_isPlaying)
            svc->play();
        else
            svc->pause();
    }

    if (m_isPlaying)
        m_positionTimer.Start(500);
    else
        m_positionTimer.Stop();

    dispatchPlaybackChanged();
}

void BungalowApp::seekTo(int posMs) {
    if (!m_hasCurrent) return;

    m_positionMs = posMs;
    if (MediaService* svc = getActiveService())
        svc->seek(posMs);

    dispatchPlaybackChanged();
}

void BungalowApp::playbackNext() {
    stopCurrentPlayback();

    const int next = m_queueIndex + 1;
    if (next < static_cast<int>(m_queueEntries.size()))
        playFromIndex(next);
    else
        dispatchPlaybackChanged(); // end of queue — stay stopped
}

void BungalowApp::playbackPrev() {
    if (m_positionMs > 3000) {
        seekTo(0);
        return;
    }

    if (m_queueIndex < 0) return; // nothing in queue

    stopCurrentPlayback();

    int prev = m_queueIndex - 1;
    while (prev >= 0 && !m_queueEntries[prev].playable)
        --prev;

    if (prev >= 0)
        playFromIndex(prev);
    else
        playFromIndex(m_queueIndex); // already at first playable — restart
}

// ── Internal helpers ──────────────────────────────────────────────────────────

void BungalowApp::dispatchPlaybackChanged() {
    auto* args = new space::SPPlaybackStateEventArgs(
        m_isPlaying, m_positionMs, m_durationMs);
    m_playbackEvents.dispatchEvent("playback:changed", args, nullptr);
}

void BungalowApp::onPositionTimer(wxTimerEvent& /*event*/) {
    if (!m_isPlaying || !m_hasCurrent) return;

    if (MediaService* svc = getActiveService()) {
        m_positionMs = svc->getPositionMs();
        // Refresh duration (AVAudioPlayer might not have it ready immediately)
        if (m_durationMs == 0)
            m_durationMs = svc->getDurationMs();
    } else {
        m_positionMs += 500;
    }

    // Detect natural track completion — advance to next in queue
    if (m_durationMs > 0 && m_positionMs >= m_durationMs) {
        m_positionMs = m_durationMs;
        playbackNext();
        return;
    }

    auto* args = new space::SPPlaybackStateEventArgs(
        m_isPlaying, m_positionMs, m_durationMs);
    m_playbackEvents.dispatchEvent("playback:changed", args, nullptr);
}

void BungalowApp::setDeveloperMode(bool enabled) {
    m_developerMode = enabled;
    if (m_frame) m_frame->applyDeveloperMode(enabled);
}

void BungalowApp::setFullWidthAddressBar(bool fullWidth) {
    if (!m_main) return;
    m_main->setFullWidthAddressBar(fullWidth);
    if (m_windowElement) {
        m_windowElement->pack();
        auto* gc = m_windowElement->createGraphics();
        m_windowElement->invalidateRegion({0, 0, gc->getWidth(), gc->getHeight()});
    }
}

void BungalowApp::showWebInspector() {
    if (auto* sv = space::views::SiteView::getActiveInstance())
        sv->showInspector();
}

void BungalowApp::reloadWebPage() {
    if (auto* sv = space::views::SiteView::getActiveInstance())
        sv->reload();
}

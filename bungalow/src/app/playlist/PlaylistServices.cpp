#include "app/playlist/PlaylistServices.h"

#include "app/AppContext.h"
#include "playlist/LocalPlaylistService.h"
#include "playlist/PlaylistServices.h"
#include "playlist/RootlistEvents.h"
#include "playlist/git/GitHubPlaylistService.h"
#include "playlist/git/GitPlaylistService.h"
#include "playlist/git/GitPlaylistUri.h"
#include "playlist/git/RadiclePlaylistService.h"
#include "service/PlaylistService.h"
#include "service/ServiceManager.h"
#include "service/SessionCipher.h"

#include "ConfigView.h"
#include "Database.h"
#include "PlatformUi.h"

#include <filesystem>
#include <fstream>
#include <memory>
#include <sstream>
#include <vector>

namespace space {
namespace app {

namespace fs = std::filesystem;

namespace {

fs::path playlistDataDir() {
    return fs::u8path(platform::userDataDir()) / "playlists";
}

// Secrets (sign-ins) are kept encrypted with the platform's cipher, or not at all.
std::string loadSecret(const std::string& key) {
    auto* cipher = service::SessionCipher::instance();
    if (!cipher) return {};
    std::ifstream file(playlistDataDir() / "secrets" / (key + ".bin"), std::ios::binary);
    if (!file) return {};
    std::ostringstream blob;
    blob << file.rdbuf();
    std::string plain;
    return cipher->decrypt(blob.str(), plain) ? plain : std::string();
}

void saveSecret(const std::string& key, const std::string& value) {
    const fs::path path = playlistDataDir() / "secrets" / (key + ".bin");
    std::error_code ec;
    if (value.empty()) {
        fs::remove(path, ec);
        return;
    }
    auto* cipher = service::SessionCipher::instance();
    std::string blob;
    if (!cipher || !cipher->encrypt(value, blob)) return;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream(path, std::ios::binary | std::ios::trunc) << blob;
}

std::string trim(const std::string& s) {
    const size_t begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    return s.substr(begin, s.find_last_not_of(" \t\r\n") - begin + 1);
}

/// Whether the playlist host setting asks for Radicle.
bool isRadicleHost(const std::string& host) {
    return host == "rad" || host == "rad:" || host == "rad://" || host == "radicle";
}

#ifdef BUNGALOW_GIT
// How to run Radicle's tools, as the "radicleCommand" setting says at the time.
playlist::RadiclePlaylistService::Tools chosenRadicleTools() {
    const std::string command = views::ConfigView::getRadicleCommand();
    if (command == "native") return playlist::RadiclePlaylistService::localTools();
    if (command.rfind("wsl", 0) == 0) {
        std::string distro;
        if (const size_t flag = command.find("-d "); flag != std::string::npos) distro = trim(command.substr(flag + 3));
        return playlist::RadiclePlaylistService::wslTools(distro);
    }
#ifdef _WIN32
    return playlist::RadiclePlaylistService::wslTools(""); // Radicle runs under WSL on Windows
#else
    return playlist::RadiclePlaylistService::localTools();
#endif
}
#endif

} // namespace

void registerPlaylistServices(service::ServiceManager& services, Database& db, service::Executor background,
                              service::Executor ui) {
    services.registerService(std::make_unique<playlist::LocalPlaylistService>(
        db, [] { return views::ConfigView::getFederatedHandle(); }));

#ifdef BUNGALOW_GIT
    playlist::GitPlaylistService::Config config;
    config.cacheDir = playlistDataDir() / "git";
    config.base = [] { return views::ConfigView::getPlaylistHost(); };
    config.sshDir = fs::u8path(platform::homeDir()) / ".ssh";
    config.owner = [] { return views::ConfigView::getFederatedHandle(); };
    config.ask = [](const std::string& title, std::vector<playlist::GitPlaylistService::Field>& fields) {
        std::vector<platform::FormField> form;
        for (const auto& field : fields) {
            platform::FormField entry;
            entry.label = field.label;
            entry.value = field.value;
            entry.hint = field.hint;
            entry.required = field.required;
            form.push_back(std::move(entry));
        }
        if (!platform::showFormDialog(title, form)) return false;
        for (size_t i = 0; i < fields.size() && i < form.size(); ++i) fields[i].value = form[i].value;
        return true;
    };
    config.loadSecret = loadSecret;
    config.saveSecret = saveSecret;
    config.background = std::move(background);
    config.ui = std::move(ui);
    // Any repository; GitHub's outranks it for github.com.
    services.registerService(std::make_unique<playlist::GitPlaylistService>(config));
    services.registerService(std::make_unique<playlist::GitHubPlaylistService>(config));

    // Radicle's repositories, rad://…, with clones of their own.
    playlist::RadiclePlaylistService::Tools radicle;
    radicle.run = [](const std::vector<std::string>& argv) { return chosenRadicleTools().run(argv); };
    radicle.path = [](const fs::path& path) { return chosenRadicleTools().path(path); };
    playlist::GitPlaylistService::Config radicleConfig = config;
    radicleConfig.cacheDir = playlistDataDir() / "radicle";
    services.registerService(std::make_unique<playlist::RadiclePlaylistService>(radicleConfig, radicle));
#else
    (void)background;
    (void)ui;
#endif
}

namespace playlists {

service::PlaylistService* serviceFor(const std::string& uri) {
    auto* services = serviceManager();
    return services ? playlist::playlistServiceFor(*services, uri) : nullptr;
}

service::PlaylistService* hostForNewPlaylists(std::string* error) {
    auto* services = serviceManager();
    if (!services) return nullptr;
    const std::string host = views::ConfigView::getPlaylistHost();
    service::PlaylistService* found = nullptr;
    if (host.empty()) {
        for (auto* candidate : services->getServices<service::PlaylistService>())
            if (candidate->getId() == playlist::LocalPlaylistService::kId) found = candidate;
        if (!found && error) *error = "Your local playlists are turned off in Settings.";
        return found;
    }
    // Radicle needs no host: the user's node publishes the repository.
    const std::string probe = isRadicleHost(host) ? std::string("rad://zNewPlaylist")
                                                  : playlist::joinGitBase(host, "playlist");
    found = playlist::playlistServiceFor(*services, playlist::GitPlaylistUri::make(probe));
    if (!found || !(found->getFeatures() & service::PlaylistService::CreatesPlaylists)) {
        if (error) *error = "No playlist service can make playlists at " + host + ".";
        return nullptr;
    }
    return found;
}

std::string playlistUriFor(const std::string& text) {
    const std::string entered = trim(text);
    if (entered.empty()) return {};
    if (serviceFor(entered)) return entered;
    const auto remote = playlist::GitRemote::parse(entered);
    if (!remote) return {};
    // A name typed for a new playlist must not pass for a folder.
    const bool looksLikeRepository = entered.find("://") != std::string::npos || remote->scpLike || remote->isRadicle() ||
                                     (entered.size() > 4 && entered.compare(entered.size() - 4, 4, ".git") == 0);
    std::error_code ec;
    if (!looksLikeRepository && !(remote->isLocal() && fs::is_directory(fs::u8path(entered), ec))) return {};
    // rad:<RID> as Radicle prints it becomes the git URL rad://<RID>.
    const std::string uri = playlist::GitPlaylistUri::make(remote->isRadicle() ? remote->url : entered);
    return serviceFor(uri) ? uri : std::string();
}

void inBackground(std::function<void()> work, std::function<void(const std::string& error)> done) {
    const service::Executor ui = uiExecutor();
    playlistExecutor()([work = std::move(work), done = std::move(done), ui] {
        std::string error;
        try {
            work();
        } catch (const std::exception& e) {
            error = e.what();
            if (error.empty()) error = "Something went wrong.";
        }
        if (done) ui([done, error] { done(error); });
    });
}

void syncLater(const std::string& uri, std::function<void(bool changed, const std::string& error)> done) {
    auto* service = serviceFor(uri);
    if (!service || !service->isVersioned()) {
        if (done) done(false, {});
        return;
    }
    auto changed = std::make_shared<bool>(false);
    // The playlist thread stops before the services go, so the service outlives the task.
    inBackground([service, uri, changed] { *changed = service->sync(uri); },
                 [changed, done](const std::string& error) {
        if (*changed) playlist::RootlistEvents::fireChanged();
        if (done) done(*changed, error);
    });
}

} // namespace playlists
} // namespace app
} // namespace space

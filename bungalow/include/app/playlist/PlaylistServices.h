#pragma once

#include "service/BackgroundWorker.h"

#include <functional>
#include <string>

class Database;

namespace space {
namespace service {
class PlaylistService;
class ServiceManager;
} // namespace service

namespace app {

/// Registers the built-in playlist services: the user's local playlists
/// (playlist::LocalPlaylistService) and, in a build with git, git
/// repositories (playlist::GitPlaylistService) with GitHub's on top
/// (playlist::GitHubPlaylistService), and Radicle's
/// (playlist::RadiclePlaylistService). `background` checks sign-ins; `ui` is
/// where they report. Plugins add their own playlist services after these.
void registerPlaylistServices(service::ServiceManager& services, Database& db, service::Executor background,
                              service::Executor ui);

/// Playlist actions shared by the sidebar and the playlist view. UI thread.
namespace playlists {

/// The service hosting the playlist `uri`, nullptr when none does.
service::PlaylistService* serviceFor(const std::string& uri);

/// The service new playlists are made with, as the "playlistHost" setting
/// says: this computer's when it is empty, Radicle's for "rad", else the
/// one for that git host.
/// nullptr, with the reason in `error`, when there is none.
service::PlaylistService* hostForNewPlaylists(std::string* error = nullptr);

/// The playlist URI for what the user entered: a playlist URI as it is, the
/// URL of a git repository (or a Radicle id, rad:z…) as its musik:playlist:git:
/// URI; "" for anything else.
std::string playlistUriFor(const std::string& text);

/// Runs `work` on the playlist thread, then `done` on the UI thread with the
/// message of what it threw ("" when it didn't).
void inBackground(std::function<void()> work, std::function<void(const std::string& error)> done);

/// Syncs the playlist when its service is versioned: pulls the host's
/// changes and pushes the user's. RootlistEvents fire when it changed here.
/// `done` (optional) gets whether it changed and the error.
void syncLater(const std::string& uri, std::function<void(bool changed, const std::string& error)> done = {});

} // namespace playlists
} // namespace app
} // namespace space

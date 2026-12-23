#pragma once

#include "service/BackgroundWorker.h"

#include <sqlite3.h>

class Database;
class DownloadManager;

namespace space {
namespace service { class ServiceManager; }
namespace plugin { class PluginManager; }

namespace app {

/// Services of the running BungalowApp that built-in features construct
/// their views with. Null before the app has opened them.
Database* database();
sqlite3* databaseHandle();
DownloadManager* downloadManager();
service::ServiceManager* serviceManager();
/// The loaded plugins. UI thread only.
plugin::PluginManager* pluginManager();

/// Runs tasks on the thread remote catalogues are asked on, apart from the one
/// playback lookups use. Tasks are dropped once the app is shutting down.
/// Call it on the UI thread.
service::Executor catalogueExecutor();
/// Runs tasks on the thread playlists are synced on (git fetches and pushes,
/// forks), apart from the catalogues'. Tasks are dropped once the app is
/// shutting down. Call it on the UI thread.
service::Executor playlistExecutor();
/// Runs tasks on the UI thread. The executor may be used from any thread.
service::Executor uiExecutor();

} // namespace app
} // namespace space

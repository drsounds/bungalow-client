#include "app/AppContext.h"

#include "BungalowApp.h"
#include "Database.h"

namespace space {
namespace app {

Database* database() {
    auto* app = BungalowApp::current();
    return app ? app->getDatabase() : nullptr;
}

sqlite3* databaseHandle() {
    Database* db = database();
    return db ? db->handle() : nullptr;
}

DownloadManager* downloadManager() {
    auto* app = BungalowApp::current();
    return app ? app->getDownloadManager() : nullptr;
}

service::ServiceManager* serviceManager() {
    auto* app = BungalowApp::current();
    return app ? &app->getServiceManager() : nullptr;
}

plugin::PluginManager* pluginManager() {
    auto* app = BungalowApp::current();
    return app ? app->getPluginManager() : nullptr;
}

service::Executor catalogueExecutor() {
    return [](std::function<void()> task) {
        if (auto* app = BungalowApp::current())
            if (auto* worker = app->getCatalogueWorker()) worker->post(std::move(task));
    };
}

service::Executor playlistExecutor() {
    return [](std::function<void()> task) {
        if (auto* app = BungalowApp::current())
            if (auto* worker = app->getPlaylistWorker()) worker->post(std::move(task));
    };
}

service::Executor uiExecutor() {
    auto* app = BungalowApp::current();
    return app ? app->getUiExecutor() : service::Executor([](std::function<void()>) {});
}

} // namespace app
} // namespace space

#pragma once

#include "app/catalogue/ReleaseAssembly.h"
#include "app/catalogue/ReleaseTableView.h"
#include "service/BackgroundWorker.h"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// bungalow:upc:<code> (also musik:upc:<code>): one release put together from everything the
/// installed sources say of it: the library and every MusicCatalogueService that has the UPC. The
/// same song on several sources is one track row, and the same release on several is one release
/// row; both open to list the sources' copies (the release's with the tracks a source lacks in
/// red; a track's with the services that can play it). Rows are the library's track table, so they
/// play, save and are dragged like its tracks. A release the library holds can be edited here.
///
/// The library and what the EntityStore already knows of the release (such as from an artist's page)
/// show at once; the catalogues, asked on the background executor, are stored there as they answer.
class ReleaseView final : public ReleaseTableView {
public:
    ReleaseView(SPElement* parent, Database* db, service::Executor background, service::Executor ui,
                std::function<std::vector<service::MusicCatalogueService*>()> catalogues);
    ~ReleaseView() override;

    bool acceptsUri(const std::string& uri) override;
    void navigate(const std::string& uri) override;
    std::string getType() override { return "releaseview"; }

protected:
    void reload() override;
    void onToolButton(const std::string& id) override;

private:
    void fetch();
    void reportError(const std::string& error);

    service::Executor m_background;
    service::Executor m_ui;
    std::function<std::vector<service::MusicCatalogueService*>()> m_catalogues;

    std::string m_upc;
    std::string m_errors;                 // "<source>: <error>; ..." of those that couldn't be asked
    std::size_t m_pending = 0;            // the catalogues still being asked
    bool m_found = false;                 // some source has the release
    // The number of the newest navigation; 0 once the view is gone.
    std::shared_ptr<std::atomic<std::uint64_t>> m_latest = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::uint64_t m_sequence = 0;
};

} // namespace catalogue
} // namespace app
} // namespace space

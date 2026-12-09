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
/// The library answers at once and the catalogues, asked on the background executor, as they
/// come, the latest navigation winning.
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
    void storeAnswer(SourceRelease answer);
    std::string status() const;

    service::Executor m_background;
    service::Executor m_ui;
    std::function<std::vector<service::MusicCatalogueService*>()> m_catalogues;

    std::string m_upc;
    std::vector<SourceRelease> m_answers; // the catalogues that have answered
    std::size_t m_pending = 0;            // the catalogues still being asked
    // The number of the newest navigation; 0 once the view is gone.
    std::shared_ptr<std::atomic<std::uint64_t>> m_latest = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::uint64_t m_sequence = 0;
};

} // namespace catalogue
} // namespace app
} // namespace space

#pragma once

#include "app/catalogue/CatalogueUri.h"
#include "app/library/MusicBrowseView.h"
#include "service/BackgroundWorker.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// Base of the catalogue browsing pages, one view per Kind and shared by
/// every catalogue: the URI names the MusicCatalogueService. A page seen before
/// is shown at once from the view cache, then fetched anew on the background
/// executor, the latest navigation winning; a line above the table says what is
/// shown. What is fetched goes into the view cache and the entity registry. The tab bar's "Search..." button searches
/// the catalogue.
class CatalogueView : public views::MusicBrowseView {
public:
    ~CatalogueView() override;

    bool acceptsUri(const std::string& uri) override;
    void navigate(const std::string& uri) override;

protected:
    CatalogueView(SPElement* parent, Database* db, service::Executor background, service::Executor ui,
                  Kind kind, const std::string& title, std::vector<MusicColumn> columns);

    /// Fill the table's rows from @p results.
    virtual void show(const CatalogueResults& results, MusicEntityDataSource& source) = 0;

    /// Open another page of the catalogue being shown.
    void openPage(Kind kind, const std::string& artist, const std::string& release);

    void reload() override;
    void onToolButton(const std::string& id) override;
    // Catalogues are read-only: there is nothing to delete.
    std::function<void()> onDeleteRows(Page&, const std::vector<int>&) override { return {}; }
    bool confirmsDelete() const override { return false; }

private:
    enum class State { Idle, Loading, Loaded, Failed };

    void fetch();
    std::string status(const std::string& catalogueName) const;

    const Kind m_kind;
    service::Executor m_background;
    service::Executor m_ui;
    CatalogueUri m_uri;
    CatalogueResults m_results;
    bool m_earlier = false; // m_results come from the view cache
    State m_state = State::Idle;
    std::string m_error;
    // The number of the newest navigation; 0 once the view is gone.
    std::shared_ptr<std::atomic<std::uint64_t>> m_latest = std::make_shared<std::atomic<std::uint64_t>>(0);
    std::uint64_t m_sequence = 0;
};

/// bungalow:catalog:<service>:artists. An artist opens their releases.
class ArtistsCatalogueView final : public CatalogueView {
public:
    ArtistsCatalogueView(SPElement* parent, Database* db, service::Executor background, service::Executor ui);
    std::string getType() override { return "artistscatalogueview"; }

protected:
    void show(const CatalogueResults& results, MusicEntityDataSource& source) override;
    void onActivate(Page& page, int row) override;
    void onContextMenu(Page& page, int row) override;
};

/// bungalow:catalog:<service>:releases. A release opens its recordings.
class ReleasesCatalogueView final : public CatalogueView {
public:
    ReleasesCatalogueView(SPElement* parent, Database* db, service::Executor background, service::Executor ui);
    std::string getType() override { return "releasescatalogueview"; }

protected:
    void show(const CatalogueResults& results, MusicEntityDataSource& source) override;
    void onActivate(Page& page, int row) override;
    void onContextMenu(Page& page, int row) override;
};

/// bungalow:catalog:<service>:recordings. A recording plays; its context menu
/// saves it to the library.
class RecordingsCatalogueView final : public CatalogueView {
public:
    RecordingsCatalogueView(SPElement* parent, Database* db, service::Executor background, service::Executor ui);
    std::string getType() override { return "recordingscatalogueview"; }

protected:
    void show(const CatalogueResults& results, MusicEntityDataSource& source) override;
    void onActivate(Page& page, int row) override;
    void onContextMenu(Page& page, int row) override;
};

} // namespace catalogue
} // namespace app
} // namespace space

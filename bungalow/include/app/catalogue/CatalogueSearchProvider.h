#pragma once

#include "app/catalogue/EntityRegistry.h"
#include "search/SearchProvider.h"
#include "service/BackgroundWorker.h"
#include "service/MusicCatalogueService.h"

#include "SPBnkStore.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {

/// Searches every installed MusicCatalogueService for artists and releases,
/// whose results open the catalogue's releases and recordings pages.
///
/// Catalogues are remote, so search() never asks them itself: a query is
/// fetched on the background executor while search() answers with what it was
/// answered before (this session, or from the view cache), or else with a
/// "Searching …" row per catalogue. When the answers arrive they are cached and
/// the changed callback runs, so the search view can ask again. An answer older
/// than a minute is still shown, and asked for anew.
///
/// search() is called on the UI thread.
class CatalogueSearchProvider : public search::SearchProvider {
public:
    using Catalogues = std::function<std::vector<service::MusicCatalogueService*>()>;

    /// Answers are kept in @p cache and the entities in them in @p registry,
    /// when given; both must outlive the background executor.
    CatalogueSearchProvider(Catalogues catalogues, service::Executor background,
                            service::Executor ui, std::function<void()> changed,
                            SPBnkStore* cache = nullptr,
                            catalogue::EntityRegistry* registry = nullptr);
    ~CatalogueSearchProvider() override;

    std::string getId() const override { return "search.catalogue"; }
    std::string getName() const override { return "Catalogue"; }
    std::vector<search::SearchResult> search(const std::string& query) override;

private:
    struct State;

    Catalogues m_catalogues;
    service::Executor m_background;
    service::Executor m_ui;
    SPBnkStore* m_cache;
    catalogue::EntityRegistry* m_registry;
    // Fetches in flight hold it weakly, and are dropped once it is gone.
    std::shared_ptr<State> m_state;
};

} // namespace app
} // namespace space

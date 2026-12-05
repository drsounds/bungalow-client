#pragma once

#include "search/SearchProvider.h"
#include "service/BackgroundWorker.h"
#include "service/MusicCatalogueService.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {

/// Searches every installed MusicCatalogueService for artists and releases,
/// whose results open the catalogue's releases and recordings pages.
///
/// Catalogues are remote, so search() never asks them itself: a new query is
/// fetched on the background executor while search() answers with a "Searching
/// …" row per catalogue. When the answers arrive they are cached and the
/// changed callback runs, so the search view can ask again.
///
/// search() is called on the UI thread.
class CatalogueSearchProvider : public search::SearchProvider {
public:
    using Catalogues = std::function<std::vector<service::MusicCatalogueService*>()>;

    CatalogueSearchProvider(Catalogues catalogues, service::Executor background,
                            service::Executor ui, std::function<void()> changed);
    ~CatalogueSearchProvider() override;

    std::string getId() const override { return "search.catalogue"; }
    std::string getName() const override { return "Catalogue"; }
    std::vector<search::SearchResult> search(const std::string& query) override;

private:
    struct State;

    Catalogues m_catalogues;
    service::Executor m_background;
    service::Executor m_ui;
    // Fetches in flight hold it weakly, and are dropped once it is gone.
    std::shared_ptr<State> m_state;
};

} // namespace app
} // namespace space

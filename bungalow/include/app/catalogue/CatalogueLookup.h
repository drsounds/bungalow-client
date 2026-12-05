#pragma once

#include "app/catalogue/EntityRegistry.h"
#include "service/BackgroundWorker.h"
#include "service/MusicCatalogueService.h"

#include <functional>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace catalogue {

/// Asks the catalogues about musik: URIs the registry doesn't know yet, and
/// records what they answer. One URI at a time, each queued on the background
/// executor only once the one before it is answered, so that a long playlist
/// doesn't shut out browsing and searching.
///
/// A URI no catalogue knows is not asked about again; one that couldn't be
/// asked about is, on a later request. Use it on the UI thread.
class CatalogueLookup {
public:
    using Catalogues = std::function<std::vector<service::MusicCatalogueService*>()>;

    /// @p registry must outlive the background executor.
    CatalogueLookup(Catalogues catalogues, service::Executor background, service::Executor ui,
                    EntityRegistry& registry);
    ~CatalogueLookup();

    /// @p found runs on the UI thread each time one of @p uris is recorded,
    /// unless the lookup is gone by then. URIs other than musik:isni:, :upc:
    /// and :isrc: ones are ignored.
    void request(const std::vector<std::string>& uris, std::function<void()> found);

private:
    struct State;
    static void next(const std::shared_ptr<State>& state);

    std::shared_ptr<State> m_state;
};

} // namespace catalogue
} // namespace app
} // namespace space

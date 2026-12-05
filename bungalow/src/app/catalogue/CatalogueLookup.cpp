#include "app/catalogue/CatalogueLookup.h"

#include <deque>
#include <exception>
#include <set>
#include <utility>

namespace space {
namespace app {
namespace catalogue {
namespace {

enum class Outcome { Found, Unknown, Failed };

bool identifierOf(const std::string& uri, const char* prefix, std::string& out) {
    const std::string p = prefix;
    if (uri.size() <= p.size() || uri.compare(0, p.size(), p) != 0) return false;
    out = uri.substr(p.size());
    return true;
}

bool askable(const std::string& uri) {
    std::string id;
    return identifierOf(uri, "musik:isni:", id) || identifierOf(uri, "musik:upc:", id) ||
           identifierOf(uri, "musik:isrc:", id);
}

// Runs off the UI thread. The answer is recorded under the identifier asked
// for, however the catalogue spells it.
bool ask(service::MusicCatalogueService& source, const std::string& uri, EntityRegistry& registry) {
    std::string id;
    if (identifierOf(uri, "musik:isni:", id)) {
        auto artist = source.getArtistByIsni(id);
        if (!artist || artist->name.empty()) return false;
        artist->isni = id;
        registry.record(source.getId(), *artist);
    } else if (identifierOf(uri, "musik:upc:", id)) {
        auto release = source.getReleaseByUpc(id);
        if (!release || release->title.empty()) return false;
        release->upc = id;
        registry.record(source.getId(), *release);
    } else if (identifierOf(uri, "musik:isrc:", id)) {
        auto recording = source.getRecordingByIsrc(id);
        if (!recording || recording->title.empty()) return false;
        recording->isrc = id;
        registry.record(source.getId(), *recording);
    } else {
        return false;
    }
    return true;
}

} // namespace

struct CatalogueLookup::State {
    struct Wanted {
        std::string uri;
        std::function<void()> found;
    };

    Catalogues catalogues;
    service::Executor background;
    service::Executor ui;
    EntityRegistry* registry = nullptr;
    std::deque<Wanted> queue;
    std::set<std::string> asked; // queued, in flight, or unknown to every catalogue
    bool busy = false;
};

CatalogueLookup::CatalogueLookup(Catalogues catalogues, service::Executor background, service::Executor ui,
                                 EntityRegistry& registry)
    : m_state(std::make_shared<State>()) {
    m_state->catalogues = std::move(catalogues);
    m_state->background = std::move(background);
    m_state->ui = std::move(ui);
    m_state->registry = &registry;
}

CatalogueLookup::~CatalogueLookup() = default;

void CatalogueLookup::request(const std::vector<std::string>& uris, std::function<void()> found) {
    for (const auto& uri : uris) {
        if (!askable(uri) || !m_state->asked.insert(uri).second) continue;
        m_state->queue.push_back({uri, found});
    }
    next(m_state);
}

void CatalogueLookup::next(const std::shared_ptr<State>& state) {
    if (state->busy || state->queue.empty()) return;
    const auto catalogues = state->catalogues();
    if (catalogues.empty()) {
        // Nobody to ask yet: forget, so a later request asks.
        for (const auto& wanted : state->queue) state->asked.erase(wanted.uri);
        state->queue.clear();
        return;
    }
    State::Wanted wanted = std::move(state->queue.front());
    state->queue.pop_front();
    state->busy = true;

    const std::weak_ptr<State> weak = state;
    const service::Executor ui = state->ui;
    EntityRegistry* registry = state->registry;
    state->background([catalogues, wanted, weak, ui, registry] {
        Outcome outcome = Outcome::Unknown;
        for (auto* source : catalogues) {
            try {
                if (ask(*source, wanted.uri, *registry)) {
                    outcome = Outcome::Found;
                    break;
                }
            } catch (const std::exception&) {
                outcome = Outcome::Failed;
            }
        }
        ui([weak, wanted, outcome] {
            const auto live = weak.lock();
            if (!live) return;
            live->busy = false;
            if (outcome != Outcome::Unknown) live->asked.erase(wanted.uri);
            if (outcome == Outcome::Found && wanted.found) wanted.found();
            next(live);
        });
    });
}

} // namespace catalogue
} // namespace app
} // namespace space

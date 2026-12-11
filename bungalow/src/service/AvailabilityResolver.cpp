#include "service/AvailabilityResolver.h"

#include "service/LocalMediaService.h"
#include "service/MusicService.h"

#include <optional>
#include <utility>

namespace space {
namespace service {

AvailabilityResolver::AvailabilityResolver(ServiceManager& services, Executor background, Executor ui)
    : m_services(services),
      m_background(background ? std::move(background) : inlineExecutor()),
      m_ui(ui ? std::move(ui) : inlineExecutor()) {}

AvailabilityResolver::~AvailabilityResolver() = default;

TrackAvailability AvailabilityResolver::availabilityFor(const PlayRequest& request) {
    if (request.isrc.empty() && request.title.empty()) return TrackAvailability{true};

    const std::string key = request.trackKey();
    auto cached = m_cache.find(key);
    if (cached != m_cache.end()) return cached->second;

    if (m_inFlight.insert(key).second) {
        m_pending.push_back(request);
        if (!m_flushScheduled) {
            // Deferred through the UI executor, so every row asked for during
            // this paint goes into one batch.
            m_flushScheduled = true;
            std::weak_ptr<bool> alive = m_alive;
            m_ui([this, alive]() {
                if (!alive.expired()) flush();
            });
        }
    }
    // An inline executor may already have answered.
    cached = m_cache.find(key);
    if (cached != m_cache.end()) return cached->second;
    // After clear(), the last answer stands in until the new one arrives, so rows don't flicker.
    const auto stale = m_stale.find(key);
    return stale != m_stale.end() ? stale->second : TrackAvailability{};
}

namespace {

bool sameAvailability(const TrackAvailability& a, const TrackAvailability& b) {
    if (a.resolved != b.resolved || a.local != b.local || a.streamServices != b.streamServices ||
        a.versions.size() != b.versions.size())
        return false;
    for (std::size_t i = 0; i < a.versions.size(); ++i) {
        const ResolvedVersion& x = a.versions[i];
        const ResolvedVersion& y = b.versions[i];
        if (x.serviceId != y.serviceId || x.iconPath != y.iconPath || x.title != y.title || x.artist != y.artist ||
            x.uri != y.uri || x.byIsrc != y.byIsrc || x.local != y.local)
            return false;
    }
    return true;
}

} // namespace

void AvailabilityResolver::flush() {
    m_flushScheduled = false;
    if (m_pending.empty()) return;

    std::vector<PlayRequest> batch = std::move(m_pending);
    m_pending.clear();
    // The worker gets its own copies; see PlaybackCoordinator::resolveAndPlay.
    const std::vector<MusicService*> services = m_services.getServices<MusicService>();
    const std::uint64_t epoch = m_epoch;
    std::weak_ptr<bool> alive = m_alive;
    Executor ui = m_ui;
    m_background([this, alive, ui, services, epoch, batch = std::move(batch)]() {
        std::vector<std::pair<std::string, TrackAvailability>> results;
        results.reserve(batch.size());
        for (const PlayRequest& request : batch)
            results.emplace_back(request.trackKey(), probe(services, request));

        ui([this, alive, epoch, results = std::move(results)]() {
            if (alive.expired() || epoch != m_epoch) return; // destroyed, or cleared meanwhile
            // The new answers merge over what is shown; listeners only hear when something differs.
            bool changed = false;
            for (const auto& [key, availability] : results) {
                const auto shown = m_stale.find(key);
                if (shown == m_stale.end() || !sameAvailability(shown->second, availability)) changed = true;
                if (shown != m_stale.end()) m_stale.erase(shown);
                m_cache[key] = availability;
                m_inFlight.erase(key);
            }
            if (!changed) return;
            // Iterate a copy: a listener may subscribe or drop its subscription.
            auto listeners = m_listeners;
            for (const auto& weak : listeners)
                if (auto listener = weak.lock()) (*listener)();
        });
    });
}

TrackAvailability AvailabilityResolver::probe(const std::vector<MusicService*>& services,
                                              const PlayRequest& request) {
    TrackAvailability availability;
    availability.resolved = true;
    for (MusicService* ms : services) {
        std::optional<MusicService::Candidate> found;
        bool byIsrc = false;
        try {
            // The identifier first, the metadata when that finds nothing.
            if (!request.isrc.empty()) {
                found = ms->lookup(request.isrc);
                byIsrc = found.has_value();
            }
            if (!found && !request.title.empty())
                found = ms->lookupByTitleArtist(request.title, request.artist);
        } catch (...) {
            found.reset(); // a failing service just doesn't count
        }
        if (!found) continue;

        ResolvedVersion version;
        version.serviceId   = ms->getId();
        version.serviceName = ms->getName();
        version.iconPath    = ms->getIconPath();
        version.title       = found->title;
        version.artist      = found->artist;
        version.uri         = found->uri;
        version.byIsrc      = byIsrc;
        version.local       = ms->getId() == LocalMediaService::kId;
        if (version.local) {
            availability.local = true;
            availability.versions.insert(availability.versions.begin(), std::move(version));
        } else {
            availability.streamServices.push_back(ms->getName());
            availability.versions.push_back(std::move(version));
        }
    }
    return availability;
}

AvailabilityResolver::Subscription AvailabilityResolver::subscribe(std::function<void()> listener) {
    auto subscription = std::make_shared<std::function<void()>>(std::move(listener));
    // Prune the subscriptions that were dropped.
    std::vector<std::weak_ptr<std::function<void()>>> live;
    for (const auto& weak : m_listeners)
        if (!weak.expired()) live.push_back(weak);
    live.push_back(subscription);
    m_listeners = std::move(live);
    return subscription;
}

void AvailabilityResolver::clear() {
    ++m_epoch;
    // Keep what was known as a stand-in until each track is probed again.
    for (auto& entry : m_cache) m_stale[entry.first] = std::move(entry.second);
    m_cache.clear();
    m_inFlight.clear();
    m_pending.clear();
}

} // namespace service
} // namespace space

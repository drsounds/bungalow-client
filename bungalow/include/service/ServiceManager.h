#pragma once

#include "aspect/BaseAspectManager.h"
#include "service/AccountManager.h"
#include "service/Service.h"

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace space {
namespace service {

/// Registry of the installed Services, which drives their lifecycle and
/// selects them by capability:
///
///     for (MusicService* ms : services.getServices<MusicService>()) …
///     AuthAspect* auth = services.getService<AuthAspect>();
///
/// T may be Service itself, a concrete class or any capability interface,
/// including ones that don't derive from Service: a Service is offered for
/// every interface it implements. Every Service is an AuthAspect, so filter
/// on isLoggedIn()/login() rather than on the type.
///
/// The user chooses which Services are used. A disabled Service stays
/// registered, but getService() and getServices() pass it over, so nothing
/// resolves, plays or searches through it; getAllServices() still lists it,
/// for the settings that turn it on again.
class ServiceManager : public aspect::BaseAspectManager<Service> {
public:
    ServiceManager() = default;
    /// Stops and destroys every remaining Service.
    ~ServiceManager() override;

    ServiceManager(const ServiceManager&) = delete;
    ServiceManager& operator=(const ServiceManager&) = delete;

    /// Registers the Service (replacing one with the same id) and calls onCreate().
    Service* registerAspect(std::unique_ptr<Service> service) override;
    /// registerAspect() that hands back the Service with its own type —
    /// capabilities derive from Service virtually, so the Service* that
    /// registerAspect() returns can't be static_cast back down.
    template <class T>
    T* registerService(std::unique_ptr<T> service) {
        T* typed = service.get();
        return registerAspect(std::move(service)) ? typed : nullptr;
    }

    /// Calls onStop() and onDestroy(), then destroys the Service.
    void unregisterAspect(const std::string& id) override;

    /// onStart() on every Service, in registration order.
    void startAll();
    /// Whether startAll() ran (and stopAll() has not since): whoever registers
    /// a Service afterwards calls its onStart() itself.
    bool isStarted() const { return m_started; }
    /// onStop() on every Service, in registration order.
    void stopAll();
    /// Stops, destroys and unregisters every Service.
    void shutdownAll();

    /// Signs in to the Service with that id. Asynchronous: returns at once,
    /// then exactly one callback runs on the UI thread. On success the session
    /// is recorded with accounts() before onSuccess runs. An unknown id, a
    /// Service without sign-in or an invalid session report through onError.
    void login(const std::string& serviceId,
               std::function<void(const SPSession& session)> onSuccess,
               std::function<void(const std::string& error)> onError);
    /// Signs out of the Service and forgets its account.
    void logout(const std::string& serviceId);

    /// The sessions of the signed-in accounts (bungalow:accounts).
    AccountManager& accounts() { return *m_accounts; }
    const AccountManager& accounts() const { return *m_accounts; }

    /// Whether the Service with that id is used: what setEnabled() last said,
    /// else its own isEnabledByDefault(). An id nothing is registered under
    /// counts as enabled.
    bool isEnabled(const std::string& id) const;
    /// Turns the Service with that id on or off. It may be called before the
    /// Service is registered, and the choice is kept.
    void setEnabled(const std::string& id, bool enabled);

    /// The first enabled Service exposing capability T, or nullptr.
    template <class T>
    T* getService() const {
        for (Service* s : all())
            if (T* t = dynamic_cast<T*>(s))
                if (isEnabled(s->getId())) return t;
        return nullptr;
    }

    /// Every enabled Service exposing capability T, in registration order.
    template <class T>
    std::vector<T*> getServices() const {
        std::vector<T*> result;
        for (Service* s : all())
            if (T* t = dynamic_cast<T*>(s))
                if (isEnabled(s->getId())) result.push_back(t);
        return result;
    }

    /// Every Service exposing capability T, enabled or not.
    template <class T>
    std::vector<T*> getAllServices() const {
        std::vector<T*> result;
        for (Service* s : all())
            if (T* t = dynamic_cast<T*>(s)) result.push_back(t);
        return result;
    }

private:
    bool m_started = false;
    std::map<std::string, bool> m_enabled; // the user's choices, by id
    // Shared, so a sign-in finishing after the manager is gone stays safe.
    std::shared_ptr<AccountManager> m_accounts = std::make_shared<AccountManager>();
};

} // namespace service
} // namespace space

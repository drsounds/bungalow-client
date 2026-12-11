#include "playlist/PlaylistServices.h"

#include "service/PlaylistService.h"
#include "service/ServiceManager.h"

namespace space {
namespace playlist {

service::PlaylistService* playlistServiceFor(const service::ServiceManager& services, const std::string& uri) {
    service::PlaylistService* best = nullptr;
    int bestScore = 0;
    for (auto* service : services.getServices<service::PlaylistService>()) {
        const int score = service->matchUri(uri);
        if (score > bestScore) {
            best = service;
            bestScore = score;
        }
    }
    return best;
}

} // namespace playlist
} // namespace space

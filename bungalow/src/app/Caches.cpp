#include "app/Caches.h"

namespace space {
namespace app {
namespace {

// Views remembered across sessions; the least recently written go first. The
// entity registry is never trimmed: playlists depend on it.
constexpr std::size_t kViewFiles = 1000;

} // namespace

SPBnkStore& viewCache() {
    static SPBnkStore cache;
    return cache;
}

catalogue::EntityRegistry& entityRegistry() {
    static catalogue::EntityRegistry registry;
    return registry;
}

void openCaches(const std::string& directory) {
    viewCache().setDirectory(directory + "/views");
    viewCache().trim(kViewFiles);
    entityRegistry().setDirectory(directory + "/entities");
}

} // namespace app
} // namespace space

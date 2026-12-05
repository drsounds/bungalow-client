#pragma once

#include "app/catalogue/EntityRegistry.h"

#include "SPBnkStore.h"

#include <string>

namespace space {
namespace app {

/// The last data every remote view showed, by view URI (or another key of the
/// view's own), so that it can show it again at once while it asks anew.
SPBnkStore& viewCache();

/// What catalogues have told about the musik: URIs seen in their results.
catalogue::EntityRegistry& entityRegistry();

/// Keeps both under @p directory (UTF-8), as .bnk files. Until then they last
/// only as long as the process.
void openCaches(const std::string& directory);

} // namespace app
} // namespace space

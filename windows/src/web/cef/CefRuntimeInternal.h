#pragma once

#include <string>

#include "include/cef_browser.h"

// Shared between the CEF runtime and the app browsers.
namespace space {
namespace web {
namespace cef {

// Scheme serving app bundles: sp://<bundle identifier>/<path>.
inline constexpr char kAppScheme[] = "sp";

// Browser -> renderer: extra_info key holding the app's startup script.
inline constexpr char kStartupScriptKey[] = "startupScript";

// Browser -> renderer: extra_info key marking a site browser. Its startup
// script runs in main frames of any origin, without the bungalow bridge.
inline constexpr char kSiteBrowserKey[] = "siteBrowser";

// Renderer -> browser: window.bungalow.navigate(uri). Argument 0 is the URI.
inline constexpr char kNavigateMessage[] = "bungalow.navigate";

// Browser -> renderer: extra_info key marking the YouTube player's browser.
// Its page gets window.bungalowPlayer.post(message).
inline constexpr char kPlayerBrowserKey[] = "playerBrowser";

// Renderer -> browser: window.bungalowPlayer.post(message). Argument 0 is it.
inline constexpr char kPlayerMessage[] = "bungalow.player";

// Root of all CEF profile data; each app gets a subdirectory.
std::wstring cacheRoot();

// Bookkeeping so closeAllBrowsers() can wait for every browser to go away.
// Returns false once shutdown has begun; the browser must not be created.
bool beginBrowserCreation();
void abortBrowserCreation();
void browserCreated(CefRefPtr<CefBrowser> browser);
void browserClosed(CefRefPtr<CefBrowser> browser);

// Force-closes every browser and waits (up to 5 s) until they are gone,
// pumping the calling thread's messages meanwhile.
void closeAllBrowsers();

} // namespace cef
} // namespace web
} // namespace space

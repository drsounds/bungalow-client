#include "SPYouTubePlayer.h"

#include "web/CefRuntime.h"
#include "CefBrowserWindow.h"
#include "CefRuntimeInternal.h"

#include "SPElement.h"
#include "UiDispatcher.h"
#include "Win32GraphicsContext.h"

#include "include/cef_scheme.h"
#include "include/cef_stream.h"
#include "include/wrapper/cef_stream_resource_handler.h"

#include <nlohmann/json.hpp>

#include <filesystem>

namespace fs = std::filesystem;

namespace space {
namespace web {
namespace cef {
namespace {

using Callbacks = SPYouTubePlayer::Callbacks;

// The host page gets a real https origin: YouTube refuses to play embeds from
// file: or custom-scheme pages. Nothing is fetched from this host; the
// player's request context serves the page below for it.
constexpr char kPlayerHost[] = "bungalow.youtube";
constexpr char kPlayerUrl[] = "https://bungalow.youtube/player.html";
constexpr wchar_t kPlayerProfile[] = L"youtube";

// Drives the IFrame Player API and reports back through
// window.bungalowPlayer.post(), which the renderer installs.
constexpr char kPlayerPage[] = R"html(<!DOCTYPE html>
<html>
<head>
<meta charset="utf-8">
<meta name="referrer" content="strict-origin-when-cross-origin">
<style>html,body{margin:0;height:100%;background:#000;overflow:hidden}#player{width:100%;height:100%}</style>
</head>
<body>
<div id="player"></div>
<script>
var player = null, current = '';
function post(message) {
  if (window.bungalowPlayer) window.bungalowPlayer.post(JSON.stringify(message));
}
function videoId() {
  var data = player && player.getVideoData ? player.getVideoData() : null;
  return (data && data.video_id) || current;
}
function onYouTubeIframeAPIReady() {
  player = new YT.Player('player', {
    width: '100%', height: '100%',
    playerVars: { autoplay: 0, controls: 1, rel: 0, playsinline: 1, origin: location.origin },
    events: {
      onReady: function () { post({ type: 'ready' }); },
      onError: function (e) { post({ type: 'error', id: current, code: e.data }); },
      onStateChange: function (e) { post({ type: 'state', id: videoId(), state: e.data }); }
    }
  });
}
function loadVideo(id, autoplay, seconds) {
  current = id;
  var video = { videoId: id, startSeconds: seconds };
  if (autoplay) player.loadVideoById(video); else player.cueVideoById(video);
}
setInterval(function () {
  if (!current || !player || !player.getCurrentTime) return;
  post({ type: 'time', id: videoId(), position: player.getCurrentTime() || 0,
         duration: player.getDuration() || 0 });
}, 500);
</script>
<script src="https://www.youtube.com/iframe_api"></script>
</body>
</html>
)html";

class PlayerPageFactory : public CefSchemeHandlerFactory {
public:
    CefRefPtr<CefResourceHandler> Create(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, const CefString&,
                                         CefRefPtr<CefRequest>) override {
        std::string page = kPlayerPage;
        return new CefStreamResourceHandler("text/html",
                                            CefStreamReader::CreateForData(page.data(), page.size()));
    }

private:
    IMPLEMENT_REFCOUNTING(PlayerPageFactory);
};

bool isWebUrl(const std::string& url) {
    return url.rfind("https://", 0) == 0 || url.rfind("http://", 0) == 0;
}

// CEF-side handlers of the player's browser. It never leaves the player page;
// links go to the host application.
class PlayerClient : public CefClient,
                     public BrowserLifeSpanHandler,
                     public CefRequestHandler,
                     public CefContextMenuHandler {
public:
    using Handler = std::function<void(const std::string& message)>;

    PlayerClient(std::shared_ptr<WindowState> window, std::weak_ptr<Handler> messages,
                 std::weak_ptr<Callbacks> callbacks)
        : BrowserLifeSpanHandler(std::move(window))
        , m_messages(std::move(messages))
        , m_callbacks(std::move(callbacks)) {}

    CefRefPtr<CefLifeSpanHandler> GetLifeSpanHandler() override { return this; }
    CefRefPtr<CefRequestHandler> GetRequestHandler() override { return this; }
    CefRefPtr<CefContextMenuHandler> GetContextMenuHandler() override { return this; }

    bool OnBeforePopup(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, int, const CefString& targetUrl,
                       const CefString&, CefLifeSpanHandler::WindowOpenDisposition, bool, const CefPopupFeatures&,
                       CefWindowInfo&, CefRefPtr<CefClient>&, CefBrowserSettings&,
                       CefRefPtr<CefDictionaryValue>&, bool*) override {
        openExternally(targetUrl);
        return true;
    }

    bool OnBeforeBrowse(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefRefPtr<CefRequest> request,
                        bool, bool) override {
        const std::string url = request->GetURL();
        if (!frame->IsMain() || url == kPlayerUrl) return false;
        openExternally(url);
        return true;
    }

    void OnBeforeContextMenu(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame>, CefRefPtr<CefContextMenuParams>,
                             CefRefPtr<CefMenuModel> model) override {
        model->Clear();
    }

    bool OnProcessMessageReceived(CefRefPtr<CefBrowser>, CefRefPtr<CefFrame> frame, CefProcessId,
                                  CefRefPtr<CefProcessMessage> message) override {
        if (message->GetName() != kPlayerMessage || !frame->IsMain()) return false;
        std::string text = message->GetArgumentList()->GetString(0);
        space::win::postToUi([messages = m_messages, text]() {
            if (auto handler = messages.lock()) (*handler)(text);
        });
        return true;
    }

private:
    const std::weak_ptr<Handler> m_messages;
    const std::weak_ptr<Callbacks> m_callbacks;

    void openExternally(const std::string& url) {
        if (!isWebUrl(url)) return;
        space::win::postToUi([callbacks = m_callbacks, url]() {
            if (auto cb = callbacks.lock())
                if (cb->externalUrlRequested) cb->externalUrlRequested(url);
        });
    }

    IMPLEMENT_REFCOUNTING(PlayerClient);
};

class CefYouTubePlayer final : public SPYouTubePlayer {
public:
    CefYouTubePlayer(HWND parent, Callbacks callbacks)
        : m_callbacks(std::make_shared<Callbacks>(std::move(callbacks)))
        , m_messages(std::make_shared<PlayerClient::Handler>(
              [this](const std::string& message) { onMessage(message); }))
        , m_window(parent, true) {
        create();
    }

    ~CefYouTubePlayer() override {
        // Before m_window closes the browser.
        m_messages.reset();
        m_callbacks.reset();
    }

    void setBounds(int x, int y, int width, int height) override { m_window.setBounds(x, y, width, height); }
    void setVisible(bool visible) override { m_window.setVisible(visible); }

    void load(const std::string& videoId, bool autoplay) override {
        m_videoId = videoId;
        m_autoplay = autoplay;
        m_startMs = 0;
        if (m_ready) sendLoad();
    }

    // Until the page is ready, commands only change what it will be told.
    void play() override {
        m_autoplay = true;
        if (m_ready) m_window.executeScript("player.playVideo();");
    }

    void pause() override {
        m_autoplay = false;
        if (m_ready) m_window.executeScript("player.pauseVideo();");
    }

    void seek(int positionMs) override {
        m_startMs = positionMs;
        if (m_ready)
            m_window.executeScript("player.seekTo(" + std::to_string(positionMs / 1000.0) + ", true);");
    }

private:
    std::shared_ptr<Callbacks> m_callbacks;
    std::shared_ptr<PlayerClient::Handler> m_messages;
    BrowserWindow m_window;
    std::string m_videoId; // to load once the page is ready
    bool m_autoplay = false;
    int m_startMs = 0;
    bool m_ready = false;

    void create() {
        CefRequestContextSettings contextSettings;
        CefString(&contextSettings.cache_path) = (fs::path(cacheRoot()) / kPlayerProfile).wstring();
        CefRefPtr<CefRequestContext> context =
            CefRequestContext::CreateContext(contextSettings, new ColorSchemeContextHandler(m_window.state()));
        context->RegisterSchemeHandlerFactory("https", kPlayerHost, new PlayerPageFactory());

        CefRefPtr<CefDictionaryValue> extraInfo = CefDictionaryValue::Create();
        extraInfo->SetString(kStartupScriptKey, "");
        extraInfo->SetBool(kPlayerBrowserKey, true);

        m_window.create(new PlayerClient(m_window.state(), m_messages, m_callbacks), kPlayerUrl, context,
                        extraInfo);
    }

    void sendLoad() {
        if (m_videoId.empty()) return;
        m_window.executeScript("loadVideo(" + nlohmann::json(m_videoId).dump() + ", " +
                               (m_autoplay ? "true" : "false") + ", " + std::to_string(m_startMs / 1000.0) + ");");
    }

    // A message of the player page. UI thread.
    void onMessage(const std::string& text) {
        const auto message = nlohmann::json::parse(text, nullptr, false);
        if (!message.is_object()) return;
        const auto word = [&](const char* key) {
            const auto found = message.find(key);
            return found != message.end() && found->is_string() ? found->get<std::string>() : std::string();
        };
        const auto number = [&](const char* key) {
            const auto found = message.find(key);
            return found != message.end() && found->is_number() ? found->get<double>() : 0.0;
        };
        const std::string type = word("type");
        if (type == "ready") {
            m_ready = true;
            sendLoad();
            return;
        }
        // Copied: a callback may destroy this player.
        const std::shared_ptr<Callbacks> callbacks = m_callbacks;
        const std::string id = word("id");
        if (type == "state" && callbacks->stateChanged)
            callbacks->stateChanged(id, static_cast<int>(number("state")));
        else if (type == "time" && callbacks->timeChanged)
            callbacks->timeChanged(id, static_cast<int>(number("position") * 1000.0),
                                   static_cast<int>(number("duration") * 1000.0));
        else if (type == "error" && callbacks->failed)
            callbacks->failed(id, static_cast<int>(number("code")));
    }
};

} // namespace
} // namespace cef
} // namespace web

std::unique_ptr<SPYouTubePlayer> createEmbeddedYouTubePlayer(SPElement* host,
                                                             SPYouTubePlayer::Callbacks callbacks) {
    if (!web::CefRuntime::isInitialized() || !host) return nullptr;
    auto* graphics = dynamic_cast<Win32GraphicsContext*>(host->createGraphics());
    if (!graphics || !graphics->getWindow()) return nullptr;
    return std::make_unique<web::cef::CefYouTubePlayer>(graphics->getWindow(), std::move(callbacks));
}

} // namespace space

// The YouTube back-end: reading search results, resolving tracks, and driving
// the embedded player (a fake here).

#include "app/youtube/YouTubeMusicService.h"
#include "app/youtube/YouTubeSearchProvider.h"

#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace space;
using namespace space::app::youtube;
using State = space::service::MediaService::PlaybackState;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::cerr << "FAIL: " << what << "\n";
    ++failures;
}

const std::string kFirst = "aaaaaaaaaaa";
const std::string kSecond = "bbbbbbbbbbb";

const std::string kPage =
    "<script>var ytInitialData = {\"contents\":["
    "{\"videoRenderer\":{\"videoId\":\"aaaaaaaaaaa\",\"title\":{\"runs\":[{\"text\":\"A {brace} \\\"q\\\"\"}]}}},"
    "{\"videoRenderer\":{\"videoId\":\"aaaaaaaaaaa\",\"title\":{\"simpleText\":\"Again\"}}},"
    "{\"videoRenderer\":{\"videoId\":\"bbbbbbbbbbb\",\"title\":{\"simpleText\":\"B \\u0026 C\"}}}"
    "]};</script>";

// The other layout YouTube serves.
const std::string kLockupPage =
    "{\"lockupViewModel\":{\"contentId\":\"PLxxxxxxxxx\",\"contentType\":\"LOCKUP_CONTENT_TYPE_PLAYLIST\"}},"
    "{\"lockupViewModel\":{\"contentId\":\"aaaaaaaaaaa\",\"contentType\":\"LOCKUP_CONTENT_TYPE_VIDEO\","
    "\"metadata\":{\"lockupMetadataViewModel\":{\"title\":{\"content\":\"Newer\"}}}}}";

struct FakePlayer : SPYouTubePlayer {
    Callbacks callbacks;
    std::vector<std::string>& log;
    FakePlayer(Callbacks c, std::vector<std::string>& l) : callbacks(std::move(c)), log(l) {}
    void setBounds(int, int, int, int) override {}
    void setVisible(bool) override {}
    void load(const std::string& id, bool autoplay) override { log.push_back((autoplay ? "load " : "cue ") + id); }
    void play() override { log.push_back("play"); }
    void pause() override { log.push_back("pause"); }
    void seek(int ms) override { log.push_back("seek " + std::to_string(ms)); }
};

struct Listener : space::service::MediaService::PlaybackListener {
    std::vector<std::string> errors;
    int completed = 0;
    void onError(const std::string& message) override { errors.push_back(message); }
    void onCompleted() override { ++completed; }
};

struct Fixture {
    std::vector<std::string> log;
    std::vector<std::function<void()>> tasks;
    std::vector<std::string> urls;
    space::service::HttpResponse answer{200, kPage, {}};
    FakePlayer* player = nullptr;
    std::unique_ptr<YouTubeMusicService> youtube;
    Listener listener;

    Fixture() {
        YouTubeMusicService::Config config;
        config.createPlayer = [this](SPYouTubePlayer::Callbacks callbacks) {
            auto made = std::make_unique<FakePlayer>(std::move(callbacks), log);
            player = made.get();
            return std::unique_ptr<SPYouTubePlayer>(std::move(made));
        };
        config.transport = [this](const std::string& url, const std::vector<std::string>&) {
            urls.push_back(url);
            return answer;
        };
        config.background = [this](std::function<void()> task) { tasks.push_back(std::move(task)); };
        youtube = std::make_unique<YouTubeMusicService>(std::move(config));
        youtube->addPlaybackListener(&listener);
    }

    void drain() {
        auto run = std::move(tasks);
        tasks.clear();
        for (auto& task : run) task();
    }
};

void testParsing() {
    const auto videos = parseResultsPage(kPage);
    check(videos.size() == 2, "results are de-duplicated");
    check(videos.size() == 2 && videos[0].id == kFirst && videos[0].title == "A {brace} \"q\"", "runs titles");
    check(videos.size() == 2 && videos[1].title == "B & C", "simple titles are unescaped");
    check(parseResultsPage("<html>consent</html>").empty(), "a page without results");
    check(parseResultsPage("\"videoRenderer\":{\"videoId\":\"aaaaaaaaaaa\"").empty(), "a cut-off page");

    const auto newer = parseResultsPage(kLockupPage);
    check(newer.size() == 1 && newer[0].id == kFirst && newer[0].title == "Newer", "the lockup layout");

    const auto api = parseApiResponse(
        "{\"items\":[{\"id\":{\"videoId\":\"aaaaaaaaaaa\"},\"snippet\":{\"title\":\"It&#39;s\"}},"
        "{\"id\":{\"channelId\":\"x\"}}]}");
    check(api.size() == 1 && api[0].title == "It's", "API results");
    check(isVideoId("dQw4w9WgXcQ") && !isVideoId("two words!!"), "video ids");

    check(videoUrl(kFirst) == "https://www.youtube.com/watch?v=aaaaaaaaaaa", "the regular link");
    for (const char* link : {"https://www.youtube.com/watch?v=aaaaaaaaaaa", "http://youtube.com/watch?feature=x&v=aaaaaaaaaaa&t=3",
                             "https://music.youtube.com/watch?v=aaaaaaaaaaa&list=PL1", "https://youtu.be/aaaaaaaaaaa?t=5",
                             "https://www.youtube.com/shorts/aaaaaaaaaaa"})
        check(videoIdFromUrl(link) == kFirst, link);
    for (const char* other : {"https://example.com/watch?v=aaaaaaaaaaa", "https://www.youtube.com/watch?v=short",
                              "https://www.youtube.com/", "bungalow:youtube:aaaaaaaaaaa", "plain text"})
        check(videoIdFromUrl(other).empty(), other);
}

void testResolution() {
    Fixture f;
    check(!f.youtube->lookup("USRC17607839"), "no ISRC lookup");
    check(f.youtube->lookupByTitleArtist("Song", "Artist").has_value() && f.urls.empty(),
          "a title is playable without asking YouTube");
    check(!f.youtube->lookupByTitleArtist("  ", "Artist"), "a blank title isn't");
    const auto candidates = f.youtube->findCandidates("", "Song", "Some Artist");
    check(candidates.size() == 2 && candidates[0].uri == kUriPrefix + kFirst, "candidates are videos");
    check(f.urls.size() == 1 && f.urls[0].find("search_query=Some%20Artist%20Song") != std::string::npos,
          "artist and title are searched");
}

void testPlayback() {
    Fixture f;
    f.youtube->loadByTitleArtist("Song", "Artist");
    f.youtube->play();
    check(f.log.empty(), "nothing loads before the search answers");
    f.drain();
    check(f.log == std::vector<std::string>{"load " + kFirst}, "the first result starts");

    f.player->callbacks.timeChanged(kFirst, 3000, 3000);
    check(f.youtube->getPositionMs() == 2999, "the end isn't reached before the player says so");
    f.player->callbacks.stateChanged(kFirst, SPYouTubePlayer::kPaused);
    check(f.youtube->getPlaybackState() == State::Paused, "the player's controls are followed");
    f.player->callbacks.stateChanged(kFirst, SPYouTubePlayer::kEnded);
    check(f.listener.completed == 1 && f.youtube->getPositionMs() == 3000, "the end");

    f.log.clear();
    f.youtube->loadUri(kUriPrefix + kSecond);
    check(f.log == std::vector<std::string>{"pause", "cue " + kSecond}, "a video id is cued at once");
    f.youtube->play();
    check(f.log.back() == "play" && f.tasks.empty(), "then played");
    f.player->callbacks.stateChanged(kFirst, SPYouTubePlayer::kEnded);
    check(f.listener.completed == 1, "events of an earlier video are ignored");
    f.player->callbacks.failed(kSecond, 150);
    check(f.listener.errors.size() == 1 && f.youtube->getPlaybackState() == State::Error,
          "an unplayable video with no alternative fails");
}

void testFallbackAndFailures() {
    Fixture f;
    f.youtube->loadByTitleArtist("Song", "");
    f.youtube->play();
    f.drain();
    f.player->callbacks.failed(kFirst, 101);
    check(f.log.back() == "load " + kSecond && f.listener.errors.empty(), "the next result is tried");

    f.youtube->loadByTitleArtist("Old", "");
    f.youtube->loadUri(kUriPrefix + kFirst);
    f.log.clear();
    f.drain();
    check(f.log.empty(), "a superseded search is dropped");

    f.answer = {0, {}, "offline"};
    f.youtube->loadByTitleArtist("Song", "");
    f.drain();
    check(f.listener.errors.size() == 1, "a failed search is reported");
    bool threw = false;
    try {
        f.youtube->findCandidates("", "Song", "");
    } catch (const std::exception&) {
        threw = true;
    }
    check(threw, "the chooser's search throws, so the coordinator skips YouTube");
}

void testSearchProvider() {
    std::vector<std::function<void()>> tasks;
    space::service::HttpResponse answer{200, kPage, {}};
    int asked = 0, changed = 0;
    YouTubeSearchProvider::Config config;
    config.transport = [&](const std::string&, const std::vector<std::string>&) {
        ++asked;
        return answer;
    };
    config.background = [&](std::function<void()> task) { tasks.push_back(std::move(task)); };
    config.changed = [&] { ++changed; };
    YouTubeSearchProvider provider(std::move(config));

    check(provider.search("  ").empty() && tasks.empty(), "a blank query asks nothing");
    auto results = provider.search("song");
    check(results.size() == 1 && results[0].uri.empty() && asked == 0, "a notice while searching");
    provider.search(" song ");
    check(tasks.size() == 1, "a query is asked once");
    tasks[0]();
    results = provider.search("song");
    check(changed == 1 && results.size() == 2, "the videos arrive");
    check(results.size() == 2 && results[0].kind == space::search::EntityKind::Video &&
              results[0].uri == kUriPrefix + kFirst && results[0].source == "YouTube",
          "a result plays its video");

    answer = {0, {}, "offline"};
    tasks.clear();
    provider.search("other");
    tasks[0]();
    results = provider.search("other");
    check(results.size() == 1 && results[0].title == "YouTube is unavailable" && tasks.size() == 1,
          "a failure is shown, and not retried at once");
}

} // namespace

int main() {
    testParsing();
    testResolution();
    testPlayback();
    testFallbackAndFailures();
    testSearchProvider();
    if (!failures) std::cout << "YouTube tests passed\n";
    return failures ? 1 : 0;
}

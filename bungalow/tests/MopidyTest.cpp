// The Mopidy back-end: the JSON-RPC client, resolving tracks, driving a
// (fake) Mopidy server, starting it on demand, and turning services on and off.

#include "app/mopidy/MopidyMusicService.h"
#include "app/mopidy/MopidySearchProvider.h"
#include "service/ServiceManager.h"

#include <chrono>
#include <iostream>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

using namespace space;
using namespace space::app::mopidy;
using State = space::service::MediaService::PlaybackState;
using json = nlohmann::json;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::cerr << "FAIL: " << what << "\n";
    ++failures;
}

/// A Mopidy that keeps a tracklist and a playback state, and logs the calls it gets.
struct FakeMopidy {
    std::mutex mutex;
    bool up = true;
    std::string state = "stopped";
    int position = 0;
    std::vector<std::string> log;
    json searchResult = json::array();
    int trackLength = 180000;

    service::HttpResponse handle(const std::string& body) {
        std::lock_guard<std::mutex> lock(mutex);
        if (!up) return {0, {}, "connection refused"};
        const json request = json::parse(body);
        const std::string method = request.at("method");
        const json params = request.value("params", json::object());
        json result = nullptr;
        if (method == "core.get_version") {
            result = "4.0.5";
        } else if (method == "core.library.search") {
            log.push_back("search " + params.at("query").at("any").at(0).get<std::string>());
            result = searchResult;
        } else if (method == "core.tracklist.clear") {
            log.push_back("clear");
        } else if (method == "core.tracklist.add") {
            const std::string uri = params.at("uris").at(0);
            log.push_back("add " + uri);
            if (uri == "bad:uri") result = json::array();
            else result = json::array({{{"__model__", "TlTrack"}, {"tlid", 7},
                                        {"track", {{"uri", uri}, {"name", "Added"}, {"length", trackLength},
                                                   {"artists", json::array({{{"name", "Someone"}}})}}}}});
        } else if (method == "core.playback.play") {
            log.push_back("play " + std::to_string(params.at("tlid").get<int>()));
            state = "playing";
        } else if (method == "core.playback.pause") {
            log.push_back("pause");
            state = "paused";
        } else if (method == "core.playback.resume") {
            log.push_back("resume");
            state = "playing";
        } else if (method == "core.playback.stop") {
            log.push_back("stop");
            state = "stopped";
        } else if (method == "core.playback.seek") {
            log.push_back("seek " + std::to_string(params.at("time_position").get<int>()));
            position = params.at("time_position");
        } else if (method == "core.playback.get_state") {
            result = state;
        } else if (method == "core.playback.get_time_position") {
            result = position;
        } else {
            return {200, R"({"jsonrpc":"2.0","id":1,"error":{"code":-32601,"message":"Method not found"}})", {}};
        }
        return {200, json({{"jsonrpc", "2.0"}, {"id", request.at("id")}, {"result", result}}).dump(), {}};
    }

    Transport transport() {
        return [this](const std::string&, const std::string& body) { return handle(body); };
    }

    std::vector<std::string> takeLog() {
        std::lock_guard<std::mutex> lock(mutex);
        return std::exchange(log, {});
    }
    void set(const std::string& s, int pos) {
        std::lock_guard<std::mutex> lock(mutex);
        state = s;
        position = pos;
    }
};

const json kSearch = json::parse(R"([
  {"__model__":"SearchResult","uri":"local:search","tracks":[
    {"__model__":"Track","uri":"local:track:other","name":"Other Song","artists":[{"name":"Nobody"}],"length":1000},
    {"__model__":"Track","uri":"local:track:song","name":"Song","artists":[{"name":"The Band"},{"name":"Guest"}],
     "album":{"name":"Album"},"length":200000}]},
  {"__model__":"SearchResult","uri":"spotify:search","tracks":[
    {"__model__":"Track","uri":"spotify:track:x","name":"Song","artists":[{"name":"Cover Act"}]}]}
])");

struct Listener : space::service::MediaService::PlaybackListener {
    std::vector<std::string> errors;
    int completed = 0;
    std::string title;
    void onError(const std::string& message) override { errors.push_back(message); }
    void onCompleted() override { ++completed; }
    void onTrackChanged(const std::string& t, const std::string&, const std::string&) override { title = t; }
};

/// A service on a fake Mopidy, whose UI tasks wait until drain().
struct Fixture {
    FakeMopidy mopidy;
    std::mutex mutex;
    std::vector<std::function<void()>> ui;
    std::unique_ptr<MopidyMusicService> service;
    Listener listener;
    int started = 0;

    explicit Fixture(bool autoStart = false) {
        mopidy.searchResult = kSearch;
        MopidyMusicService::Config config;
        config.transport = mopidy.transport();
        config.pollInterval = std::chrono::milliseconds(5);
        config.startTimeout = std::chrono::milliseconds(150);
        config.startupTimeout = std::chrono::milliseconds(1000);
        config.ui = [this](std::function<void()> task) {
            std::lock_guard<std::mutex> lock(mutex);
            ui.push_back(std::move(task));
        };
        if (autoStart) config.ensureRunning = [this] { ++started; mopidy.up = true; return true; };
        service = std::make_unique<MopidyMusicService>(std::move(config));
        service->addPlaybackListener(&listener);
    }
    ~Fixture() { service->removePlaybackListener(&listener); }

    void drain() {
        for (;;) {
            std::vector<std::function<void()>> tasks;
            {
                std::lock_guard<std::mutex> lock(mutex);
                tasks.swap(ui);
            }
            if (tasks.empty()) return;
            for (auto& task : tasks) task();
        }
    }
    /// Lets the poller run a few times.
    void poll() {
        std::this_thread::sleep_for(std::chrono::milliseconds(60));
        drain();
    }
};

void testRpc() {
    FakeMopidy mopidy;
    MopidyRpc rpc([] { return std::string("http://x/rpc"); }, mopidy.transport());
    check(rpc.call("core.get_version") == "4.0.5", "a call returns its result");

    bool rpcError = false;
    try {
        rpc.call("core.nonsense");
    } catch (const RpcError& e) {
        rpcError = std::string(e.what()).find("Method not found") != std::string::npos;
    }
    check(rpcError, "Mopidy's error is thrown with its message");

    mopidy.up = false;
    bool unreachable = false;
    try {
        rpc.call("core.get_version");
    } catch (const UnreachableError&) {
        unreachable = true;
    }
    check(unreachable, "no answer is an UnreachableError");

    const auto tracks = parseSearchResult(kSearch);
    check(tracks.size() == 3 && tracks[1].artist == "The Band, Guest" && tracks[1].album == "Album" &&
              tracks[1].lengthMs == 200000 && tracks[0].album.empty(),
          "search results are read from every backend");
    check(parseSearchResult(json::array()).empty() && parseSearchResult(nullptr).empty(), "an empty result has no tracks");
    check(firstTlid(json::array({{{"tlid", 3}}})) == 3 && firstTlid(json::array()) == -1, "the tlid is read");
}

void testResolution() {
    Fixture f;
    check(f.service->acceptsUri("bungalow:mopidy:local:track:a") && !f.service->acceptsUri("bungalow:mopidy:") &&
              !f.service->acceptsUri("bungalow:youtube:aaaaaaaaaaa"),
          "it accepts its own URIs");
    check(!f.service->lookup("GBAYE0000001").has_value(), "no ISRC lookup");

    const auto found = f.service->lookupByTitleArtist("Song", "The Band");
    check(found && found->uri == "bungalow:mopidy:local:track:song" && found->artist == "The Band, Guest",
          "the artist picks the right match");
    check(!f.service->lookupByTitleArtist("   ", "").has_value(), "a blank title finds nothing");

    f.mopidy.searchResult = json::array({{{"tracks", json::array({{{"uri", "x:1"}, {"name", "Unrelated"}}})}}});
    check(!f.service->lookupByTitleArtist("Zed", "The Band").has_value(), "noise is not a match");
    f.mopidy.searchResult = kSearch;

    const auto candidates = f.service->findCandidates("", "Song", "The Band");
    check(candidates.size() == 3 && candidates[0].uri == "bungalow:mopidy:local:track:song" &&
              candidates[1].uri == "bungalow:mopidy:spotify:track:x" &&
              candidates[2].uri == "bungalow:mopidy:local:track:other",
          "the chooser lists the matches, best first");

    f.mopidy.up = false;
    bool threw = false;
    try {
        f.service->findCandidates("", "Fresh", "");
    } catch (const std::exception&) {
        threw = true;
    }
    check(threw, "the chooser's search throws when Mopidy is away, so the coordinator skips it");
    threw = false;
    try {
        f.service->lookupByTitleArtist("Fresh", "");
    } catch (const std::exception&) {
        threw = true;
    }
    check(threw && f.started == 0, "an availability lookup fails without starting anything");
}

void testPlayback() {
    Fixture f;
    f.service->loadUri("bungalow:mopidy:local:track:song");
    f.drain();
    check(f.mopidy.takeLog() == std::vector<std::string>{"clear", "add local:track:song"}, "loading fills the tracklist");
    check(f.service->getPlaybackState() == State::Stopped && f.service->getDurationMs() == 180000 &&
              f.listener.title == "Added",
          "a loaded track is ready, with its length");

    f.service->play();
    f.drain();
    check(f.mopidy.takeLog() == std::vector<std::string>{"play 7"} && f.service->getPlaybackState() == State::Playing,
          "play starts the track");

    f.mopidy.set("playing", 42000);
    f.poll();
    check(f.service->getPositionMs() >= 42000 && f.service->getPositionMs() < 43000, "the position follows Mopidy");

    f.service->pause();
    f.drain();
    check(f.mopidy.takeLog() == std::vector<std::string>{"pause"} && f.service->getPlaybackState() == State::Paused,
          "pause pauses");
    f.service->play();
    f.drain();
    check(f.mopidy.takeLog() == std::vector<std::string>{"resume"}, "play after pause resumes");

    f.service->seek(90000);
    f.drain();
    check(f.mopidy.takeLog() == std::vector<std::string>{"seek 90000"} && f.service->getPositionMs() >= 90000,
          "seek seeks");

    f.mopidy.set("paused", 91000);
    f.poll();
    check(f.service->getPlaybackState() == State::Paused, "a pause from another client is followed");
    f.service->play();
    f.drain();
    f.mopidy.takeLog();

    f.mopidy.set("playing", 100);
    f.poll();
    f.mopidy.set("stopped", 0);
    f.poll();
    check(f.listener.completed == 1 && f.service->getPlaybackState() == State::Stopped &&
              f.service->getPositionMs() == f.service->getDurationMs(),
          "the end of the track is noticed");
    f.poll();
    check(f.listener.completed == 1, "it is reported once");

    f.service->play();
    f.drain();
    check(f.mopidy.takeLog() == std::vector<std::string>{"play 7"}, "a finished track plays again from the start");
    f.service->stop();
    f.drain();
    check(f.mopidy.takeLog() == std::vector<std::string>{"stop"} && f.service->getPlaybackState() == State::Stopped &&
              f.service->getPositionMs() == 0,
          "stop stops and rewinds");
}

void testTracksThatDontPlayNormally() {
    Fixture f;
    f.service->loadUri("bungalow:mopidy:local:track:song");
    f.service->play();
    f.drain();
    f.mopidy.set("stopped", 0); // Mopidy never gets going
    f.poll();
    check(f.listener.errors.empty(), "a track is given time to start");
    std::this_thread::sleep_for(std::chrono::milliseconds(200));
    f.poll();
    check(f.listener.errors.size() == 1 && f.service->getPlaybackState() == State::Error,
          "a track that never starts is an error");

    Fixture g;
    g.mopidy.trackLength = 50; // over before the first poll saw it play
    g.service->loadUri("bungalow:mopidy:local:track:song");
    g.service->play();
    g.drain();
    g.mopidy.set("stopped", 0);
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    g.poll();
    check(g.listener.completed == 1 && g.listener.errors.empty(), "a track too short to be seen playing still completes");

    Fixture h;
    h.service->pause();
    check(h.service->getPlaybackState() == State::Idle, "pausing nothing changes nothing");
    h.service->play();
    check(h.service->getPlaybackState() == State::Idle, "playing nothing changes nothing");
}

void testLoadingAhead() {
    Fixture f;
    f.service->loadByTitleArtist("Song", "The Band");
    f.service->play(); // before the search is answered
    check(f.service->getPlaybackState() == State::Playing, "play while loading shows playing");
    f.drain();
    const auto log = f.mopidy.takeLog();
    check(log == std::vector<std::string>{"search Song", "clear", "add local:track:song", "play 7"},
          "the best match is loaded and then played");

    f.service->loadUri("bungalow:mopidy:bad:uri");
    f.drain();
    check(f.listener.errors.size() == 1 && f.service->getPlaybackState() == State::Error, "a track Mopidy rejects is an error");

    f.mopidy.searchResult = json::array();
    f.service->loadByTitleArtist("Nothing", "");
    f.drain();
    check(f.listener.errors.size() == 2, "a search without matches is an error");
}

void testStartingMopidy() {
    Fixture f(true);
    f.mopidy.up = false;
    f.service->loadUri("bungalow:mopidy:local:track:song");
    f.drain();
    check(f.started == 1 && f.service->getPlaybackState() == State::Stopped && f.listener.errors.empty(),
          "a Mopidy that is not running is started and then used");

    Fixture g(true);
    g.mopidy.up = false;
    g.mopidy.searchResult = kSearch;
    // ensureRunning "succeeds" without bringing Mopidy up: nothing answers in the end.
    MopidyMusicService::Config config;
    config.transport = g.mopidy.transport();
    config.ensureRunning = [&] { ++g.started; return true; };
    config.startupTimeout = std::chrono::milliseconds(300);
    config.ui = [&](std::function<void()> task) { g.ui.push_back(std::move(task)); };
    MopidyMusicService stuck(std::move(config));
    bool threw = false;
    try {
        stuck.findCandidates("", "Song", "");
    } catch (const std::exception&) {
        threw = true;
    }
    check(threw && g.started == 1, "a Mopidy that never comes up is given up on");
    try {
        stuck.findCandidates("", "Song again", "");
    } catch (const std::exception&) {
    }
    check(g.started == 1, "it isn't restarted again at once");
}

void testSearchProvider() {
    std::vector<std::function<void()>> tasks;
    bool on = true;
    int changed = 0;
    MopidySearchProvider::Config config;
    config.find = [](const std::string&) { return parseSearchResult(kSearch); };
    config.enabled = [&] { return on; };
    config.background = [&](std::function<void()> task) { tasks.push_back(std::move(task)); };
    config.changed = [&] { ++changed; };
    MopidySearchProvider provider(std::move(config));

    check(provider.search("  ").empty() && tasks.empty(), "a blank query asks nothing");
    check(provider.search("song").empty() && tasks.size() == 1, "nothing is listed while searching");
    tasks[0]();
    const auto results = provider.search("song");
    check(changed == 1 && results.size() == 3 && results[1].uri == "bungalow:mopidy:local:track:song" &&
              results[1].source == "Mopidy" && results[1].release == "Album" &&
              results[1].kind == search::EntityKind::Track,
          "the tracks arrive and play through Mopidy");
    on = false;
    check(provider.search("song").empty() && provider.search("new").empty() && tasks.size() == 1,
          "a service turned off lists nothing and asks nothing");
}

struct Dummy : service::MusicService {
    std::string id;
    bool byDefault;
    Dummy(std::string i, bool d) : id(std::move(i)), byDefault(d) {}
    std::string getId() const override { return id; }
    std::string getName() const override { return id; }
    bool isEnabledByDefault() const override { return byDefault; }
    bool acceptsUri(const std::string&) const override { return false; }
    void loadUri(const std::string&) override {}
    void play() override {}
    void pause() override {}
    void stop() override {}
    void seek(int) override {}
    std::optional<Candidate> lookup(const std::string&) override { return std::nullopt; }
};

void testEnabling() {
    service::ServiceManager services;
    services.registerService(std::make_unique<Dummy>("a", true));
    services.registerService(std::make_unique<Dummy>("b", false));
    check(services.isEnabled("a") && !services.isEnabled("b"), "a service is on unless it says otherwise");
    check(services.getServices<service::MusicService>().size() == 1 && services.getAllServices<service::MusicService>().size() == 2,
          "a service that is off is passed over, but still listed");
    services.setEnabled("b", true);
    services.setEnabled("a", false);
    auto on = services.getServices<service::MusicService>();
    check(on.size() == 1 && on[0]->getId() == "b" && services.getService<service::MusicService>() == on[0],
          "the user's choice beats the default");
    services.setEnabled("late", false); // before the service exists
    services.registerService(std::make_unique<Dummy>("late", true));
    check(!services.isEnabled("late") && services.get("late") != nullptr, "a choice made ahead is kept");
    check(MopidyMusicService(MopidyMusicService::Config()).isEnabledByDefault() == false, "Mopidy waits to be turned on");
}

} // namespace

int main() {
    testRpc();
    testResolution();
    testPlayback();
    testTracksThatDontPlayNormally();
    testLoadingAhead();
    testStartingMopidy();
    testSearchProvider();
    testEnabling();
    if (!failures) std::cout << "Mopidy tests passed\n";
    return failures ? 1 : 0;
}

// The catalogue framework and the MusicBrainz service behind it: catalogue
// URIs, the requests MusicBrainz is sent and how its answers are read, the
// catalogue search provider, and saving catalogue recordings to the library.
// No network: the service is given a canned transport. Pass --live to also ask
// the real MusicBrainz.

#include "Database.h"
#include "app/catalogue/CatalogueCache.h"
#include "app/catalogue/CatalogueEntities.h"
#include "app/catalogue/CatalogueLibrary.h"
#include "app/catalogue/CatalogueLookup.h"
#include "app/catalogue/CatalogueSearchProvider.h"
#include "app/catalogue/CatalogueUri.h"
#include "app/library/MusicEntityRepository.h"
#include "app/musicbrainz/MusicBrainzService.h"
#include "search/SearchManager.h"

#include <chrono>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

using namespace space;
using namespace space::app;
using catalogue::CatalogueUri;
using catalogue::Kind;
using Recording = service::MusicCatalogueService::Recording;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (ok) return;
    std::cerr << "FAIL: " << what << "\n";
    ++failures;
}

/// A MusicBrainz that answers every request with the same canned response.
struct FakeWeb {
    service::HttpResponse response{200, "{}", ""};
    std::vector<std::string> urls;
    std::string userAgent;

    musicbrainz::MusicBrainzService::Transport transport() {
        return [this](const std::string& url, const std::string& agent) {
            urls.push_back(url);
            userAgent = agent;
            return response;
        };
    }
};

const char* const kRecordings = R"({"recordings":[
  {"id":"r1","title":"Heroes","length":371000,"isrcs":["GBAYE7700001","X"],
   "artist-credit":[{"name":"David Bowie","joinphrase":" & "},{"name":"Brian Eno"}]},
  {"id":"r2","title":"Untitled","length":null}
]})";

template <class Call>
bool throwsError(Call call) {
    try {
        call();
    } catch (const std::runtime_error&) {
        return true;
    }
    return false;
}

void testUris() {
    const CatalogueUri uri{"com.acme:catalogue", Kind::Releases, "AC/DC & #1 ?", "a-b", ""};
    const std::string text = uri.toString();
    check(text.find('#') == std::string::npos && text.find(' ') == std::string::npos,
          "parameters are encoded");
    const auto parsed = CatalogueUri::parse(text);
    check(parsed && parsed->serviceId == uri.serviceId && parsed->kind == Kind::Releases &&
              parsed->query == uri.query && parsed->artist == "a-b" && parsed->release.empty(),
          "a catalogue URI round-trips, colons in the service id included");
    check(CatalogueUri{"musicbrainz", Kind::Artists, "", "", ""}.toString() ==
              "bungalow:catalog:musicbrainz:artists",
          "a page without parameters has no query");
    check(!CatalogueUri::parse("bungalow:catalog:musicbrainz:labels") &&
              !CatalogueUri::parse("bungalow:catalog:artists") &&
              !CatalogueUri::parse("bungalow:library:artists"),
          "other URIs are not catalogue pages");
    check(catalogue::formatDuration(0).empty() && catalogue::formatDuration(61000) == "1:01" &&
              catalogue::formatDuration(3725000) == "1:02:05",
          "durations are formatted");
}

void testMusicBrainz() {
    FakeWeb web;
    musicbrainz::MusicBrainzService service("me@example.org\r\nX: y", web.transport(),
                                            std::chrono::milliseconds(0));
    check(service.searchArtists("  ").empty() && web.urls.empty(), "a blank search asks nothing");

    web.response.body = R"({"artists":[{"id":"a1","name":"Bowie","isnis":["0000000114448576"]}, 7]})";
    const auto artists = service.searchArtists("david bowie");
    check(artists.size() == 1 && artists[0].id == "a1" && artists[0].name == "Bowie" &&
              artists[0].isni == "0000000114448576",
          "artists are read");
    check(web.urls.back() == "https://musicbrainz.org/ws/2/artist?query=david%20bowie&limit=25&fmt=json",
          "the search URL");
    check(web.userAgent == "Bungalow/1.0.0 ( me@example.orgX: y )", "the contact can't add headers");
    service.setContact("");
    service.searchArtists("x");
    check(web.userAgent == "Bungalow/1.0.0", "no contact, no parentheses");

    web.response.body = R"({"releases":[{"id":"l1","title":"Low","date":"1977","barcode":null,
        "artist-credit":[{"name":"David Bowie"}]}]})";
    const auto releases = service.browseReleasesByArtist("a1", -3, 500);
    check(releases.size() == 1 && releases[0].title == "Low" && releases[0].releaseDate == "1977" &&
              releases[0].upc.empty() && releases[0].artist == "David Bowie",
          "releases are read");
    check(web.urls.back() ==
              "https://musicbrainz.org/ws/2/release?artist=a1&inc=artist-credits&limit=100&offset=0&fmt=json",
          "browsing is clamped to MusicBrainz's limits");

    web.response.body = kRecordings;
    const auto recordings = service.browseRecordingsByRelease("l1", 0, 100);
    check(recordings.size() == 2 && recordings[0].isrc == "GBAYE7700001" &&
              recordings[0].artist == "David Bowie & Brian Eno" && recordings[0].artists.size() == 2 &&
              recordings[0].durationMs == 371000,
          "recordings are read");
    check(recordings[1].isrc.empty() && recordings[1].artist.empty() && recordings[1].durationMs == 0,
          "missing fields stay empty");
    check(web.urls.back().find("inc=artist-credits+isrcs") != std::string::npos,
          "browsed recordings ask for credits and ISRCs");

    const auto byIsrc = service.getRecordingByIsrc("gb-aye-77-00001");
    check(byIsrc && byIsrc->isrc == "GBAYE7700001" &&
              web.urls.back().find("/isrc/GBAYE7700001?inc=artist-credits&fmt=json") != std::string::npos,
          "an ISRC is looked up");
    const std::size_t asked = web.urls.size();
    check(!service.getRecordingByIsrc("../artist") && !service.getReleaseByUpc("12 OR *") &&
              !service.getArtistByIsni("") && web.urls.size() == asked,
          "malformed identifiers are not sent");
    web.response.body = R"({"releases":[]})";
    check(!service.getReleaseByUpc("5099749994324"), "an unknown barcode finds nothing");
    check(web.urls.back().find("release?query=barcode%3A5099749994324&limit=1") != std::string::npos,
          "a UPC is searched as a barcode");

    web.response = {404, "", ""};
    check(!service.getRecordingByIsrc("GBAYE7700001"), "not found is not an error");
    web.response = {503, "", ""};
    const std::size_t attempts = web.urls.size();
    check(throwsError([&] { service.searchReleases("low"); }) && web.urls.size() == attempts + 3,
          "being rate limited is retried twice, then an error");
    web.response = {0, "", "offline"};
    check(throwsError([&] { service.searchReleases("low"); }), "being offline is an error");
    web.response = {200, "<html>", ""};
    check(throwsError([&] { service.searchReleases("low"); }), "an unreadable answer is an error");

    web.response = {200, "{}", ""};
    musicbrainz::MusicBrainzService slow("", web.transport(), std::chrono::milliseconds(60));
    const auto started = std::chrono::steady_clock::now();
    slow.searchArtists("a");
    slow.searchArtists("b");
    check(std::chrono::steady_clock::now() - started >= std::chrono::milliseconds(60),
          "requests are spaced out");

    web.response.body = kRecordings;
    const auto page = catalogue::fetchPage(service, *CatalogueUri::parse("bungalow:catalog:musicbrainz:recordings?release=l1"));
    check(page.recordings.size() == 2 && page.size() == 2, "a drill-down page browses");
    const std::size_t before = web.urls.size();
    check(catalogue::fetchPage(service, {"musicbrainz", Kind::Releases, "", "", ""}).size() == 0 &&
              web.urls.size() == before,
          "a page with nothing to look for asks nothing");
}

void testSearchProvider() {
    FakeWeb web;
    musicbrainz::MusicBrainzService service("", web.transport(), std::chrono::milliseconds(0));
    std::deque<std::function<void()>> background;
    int changes = 0;
    auto searches = std::make_unique<search::SearchManager>();
    searches->registerAspect(std::make_unique<CatalogueSearchProvider>(
        [&service] { return std::vector<service::MusicCatalogueService*>{&service}; },
        [&background](std::function<void()> task) { background.push_back(std::move(task)); },
        service::inlineExecutor(), [&changes] { ++changes; }));
    const auto runBackground = [&background] {
        while (!background.empty()) {
            auto task = std::move(background.front());
            background.pop_front();
            task();
        }
    };

    web.response.body = R"({"artists":[{"id":"a1","name":"Bowie"}],"releases":[{"id":"l1","title":"Low"}]})";
    auto results = searches->search("bowie");
    check(results.size() == 1 && results[0].title == "Searching MusicBrainz..." && web.urls.empty(),
          "the UI thread never asks the catalogue");
    searches->search(" bowie ");
    check(background.size() == 1, "a pending query is not asked twice");
    runBackground();
    results = searches->search("bowie");
    check(changes == 1 && results.size() == 2 && web.urls.size() == 2, "the answers are cached");
    check(results[0].uri == "bungalow:catalog:musicbrainz:releases?artist=a1" &&
              results[1].uri == "bungalow:catalog:musicbrainz:recordings?release=l1",
          "hits drill into the catalogue");

    web.response = {0, "", "offline"};
    searches->search("eno");
    runBackground();
    results = searches->search("eno");
    check(results.size() == 1 && results[0].title == "MusicBrainz is unavailable" && background.empty(),
          "a failure is reported, not retried at once");

    web.response = {200, "{}", ""};
    searches->search("iggy");
    searches.reset();
    runBackground();
    check(changes == 2, "answers arriving after the provider is gone are dropped");
}

/// A second provider, which is never reachable until told otherwise.
class OtherCatalogue : public service::MusicCatalogueService {
public:
    std::string getId() const override { return "other?#"; }
    std::string getName() const override { return "Other"; }
    std::vector<Artist> searchArtists(const std::string&) override {
        ++asked;
        return {{"o1", "", "Other Artist"}};
    }
    std::vector<Release> searchReleases(const std::string&) override { return {}; }
    std::vector<Recording> searchRecordings(const std::string&) override { return {}; }
    std::optional<Artist> getArtistByIsni(const std::string&) override { return std::nullopt; }
    std::optional<Release> getReleaseByUpc(const std::string&) override { return std::nullopt; }
    std::optional<Recording> getRecordingByIsrc(const std::string&) override { return std::nullopt; }
    int asked = 0;
};

void testSeveralProviders() {
    FakeWeb web;
    web.response.body = R"({"artists":[{"id":"a1","name":"Bowie"}]})";
    musicbrainz::MusicBrainzService first("", web.transport(), std::chrono::milliseconds(0));
    OtherCatalogue second;
    std::vector<service::MusicCatalogueService*> installed{&first};
    std::deque<std::function<void()>> background;
    CatalogueSearchProvider provider(
        [&installed] { return installed; },
        [&background](std::function<void()> task) { background.push_back(std::move(task)); },
        service::inlineExecutor(), nullptr);
    const auto runOne = [&background] {
        auto task = std::move(background.front());
        background.pop_front();
        task();
    };

    provider.search("bowie");
    runOne();
    installed.push_back(&second);
    auto results = provider.search("bowie");
    check(background.size() == 1 && results.size() == 2 && results[0].title == "Bowie" &&
              results[1].title == "Searching Other...",
          "a catalogue installed later is the only one asked");
    runOne();
    check(provider.search("bowie")[1].title == "Other Artist" && second.asked == 1, "and its hits join");

    provider.search("eno");
    check(background.size() == 2, "each catalogue is asked on its own");
    runOne();
    results = provider.search("eno");
    check(results.size() == 2 && results[0].title == "Bowie" && results[1].title == "Searching Other...",
          "one catalogue's hits don't wait for the others");
    background.clear();

    installed = {&first};
    check(provider.search("bowie").size() == 1, "a removed catalogue's hits go with it");

    const auto uri = CatalogueUri{second.getId(), Kind::Artists, "x", "", ""}.toString();
    const auto parsed = CatalogueUri::parse(uri);
    check(uri.find('#') == std::string::npos && parsed && parsed->serviceId == "other?#" && parsed->query == "x",
          "any service id fits in a URI");
}

void testLibrary() {
    namespace fs = std::filesystem;
    const fs::path path = fs::temp_directory_path() / "bungalow-catalogue-test.db";
    std::error_code ec;
    fs::remove(path, ec);
    {
        Database db(path.generic_string());
        Recording heroes{"r1", "GBAYE7700001", "Heroes", "David Bowie & Brian Eno", 371000,
                         {"David Bowie", "Brian Eno"}};
        check(!catalogue::libraryState(MusicEntityRepository(db), heroes).saved, "nothing saved yet");
        const auto trackId = catalogue::saveToLibrary(db, heroes);
        auto state = catalogue::libraryState(MusicEntityRepository(db), heroes);
        check(trackId > 0 && state.saved && state.trackId == trackId, "a recording is saved");
        check(db.getAllArtists().size() == 2, "its artists are added");
        check(catalogue::saveToLibrary(db, heroes) == trackId && db.getAllRecordings().size() == 1,
              "saving again adds nothing");
        catalogue::removeFromLibrary(db, heroes);
        state = catalogue::libraryState(MusicEntityRepository(db), heroes);
        check(!state.saved && state.trackId == trackId, "removing keeps the track");

        Recording untitled{"r2", "", "Untitled", "david bowie", 0, {"david bowie"}};
        const auto other = catalogue::saveToLibrary(db, untitled);
        check(other > 0 && other != trackId && catalogue::saveToLibrary(db, untitled) == other &&
                  db.getAllRecordings().size() == 2 && db.getAllArtists().size() == 2,
              "without an ISRC, a recording is matched by title and artists");

        const catalogue::CatalogueRecordingEntity row(heroes, state);
        check(row.text(MusicColumn::Duration) == "6:11" && row.text(MusicColumn::Saved).empty() &&
                  row.uri() == "musik:isrc:GBAYE7700001",
              "a catalogue row");
    }
    fs::remove(path, ec);
}

/// A directory for .bnk files, emptied before and after.
struct TempDir {
    std::filesystem::path path = std::filesystem::temp_directory_path() / "bungalow-cache-test";
    TempDir() { clear(); }
    ~TempDir() { clear(); }
    void clear() { std::error_code ec; std::filesystem::remove_all(path, ec); }
    std::string str(const char* name) const { return (path / name).generic_string(); }
};

void testStore() {
    TempDir dir;
    {
        SPBnkStore store;
        store.setDirectory(dir.str("store"));
        store.put("musik:upc:A", {{"name", "upper"}});
        store.put("musik:upc:a", {{"name", "lower"}});
        const std::filesystem::path path = std::filesystem::u8path(store.filePath("musik:upc:A"));
        check(path.extension() == ".bnk" && std::filesystem::exists(path), "values are written as .bnk files");
    }
    SPBnkStore store;
    store.setDirectory(dir.str("store"));
    const auto upper = store.get("musik:upc:A");
    check(upper && upper->value("name", "") == "upper" &&
              store.get("musik:upc:a")->value("name", "") == "lower",
          "values survive the process, keys differing in case included");
    store.put("broken", {{"v", 1}});
    std::ofstream(std::filesystem::u8path(store.filePath("broken")), std::ios::trunc) << "{\"v\":1}";
    store.setDirectory(dir.str("store"));
    check(!store.get("broken") && !store.get("absent"), "an unreadable file is a miss");
    store.trim(1);
    std::size_t left = 0;
    for (const auto& entry : std::filesystem::directory_iterator(dir.path / "store")) {
        (void)entry;
        ++left;
    }
    check(left == 1, "trimming keeps only so many files");
}

void testViewCacheAndRegistry() {
    TempDir dir;
    FakeWeb web;
    web.response.body = R"({"artists":[{"id":"a1","name":"Bowie","isnis":["0000000114448576"]}],
        "releases":[{"id":"l1","title":"Low","barcode":"0123","date":"1977",
                     "artist-credit":[{"name":"David Bowie"}]},{"id":"l2","title":"No barcode"}]})";
    musicbrainz::MusicBrainzService service("", web.transport(), std::chrono::milliseconds(0));
    const auto installed = [&service] { return std::vector<service::MusicCatalogueService*>{&service}; };
    std::deque<std::function<void()>> background;
    const auto later = [&background](std::function<void()> task) { background.push_back(std::move(task)); };
    const auto runBackground = [&background] {
        while (!background.empty()) {
            auto task = std::move(background.front());
            background.pop_front();
            task();
        }
    };
    const CatalogueUri pageUri{"musicbrainz", Kind::Recordings, "heroes", "", ""};

    {
        SPBnkStore views;
        views.setDirectory(dir.str("views"));
        catalogue::EntityRegistry registry;
        registry.setDirectory(dir.str("entities"));
        CatalogueSearchProvider provider(installed, later, service::inlineExecutor(), nullptr, &views,
                                         &registry);
        provider.search("bowie");
        runBackground();
        const auto hits = provider.search("bowie");
        check(hits.size() == 3 && hits[0].entityUri == "musik:isni:0000000114448576" &&
                  hits[1].entityUri == "musik:upc:0123" && hits[2].entityUri.empty(),
              "hits are dragged as their musik: URI");

        catalogue::CatalogueResults page;
        page.recordings.push_back({"r1", "GBAYE7700001", "Heroes", "David Bowie", 371000, {"David Bowie"}});
        catalogue::storePage(views, pageUri, page);
        registry.record("musicbrainz", page);
    }

    // A new session, with the catalogue out of reach.
    web.response = {0, "", "offline"};
    SPBnkStore views;
    views.setDirectory(dir.str("views"));
    catalogue::EntityRegistry registry;
    registry.setDirectory(dir.str("entities"));
    CatalogueSearchProvider provider(installed, later, service::inlineExecutor(), nullptr, &views, &registry);
    auto hits = provider.search("bowie");
    check(hits.size() == 3 && hits[0].title == "Bowie" && background.size() == 1,
          "earlier hits show at once while they are asked for anew");
    runBackground();
    hits = provider.search("bowie");
    check(hits.size() == 4 && hits[0].title == "Bowie" && hits[3].title == "MusicBrainz is unavailable",
          "a failure keeps the earlier hits");

    const auto page = catalogue::loadPage(views, pageUri);
    check(page && page->recordings.size() == 1 && page->recordings[0].durationMs == 371000 &&
              page->recordings[0].artists.size() == 1,
          "a page is remembered");
    check(!catalogue::loadPage(views, {"musicbrainz", Kind::Recordings, "other", "", ""}),
          "another page is not");

    const auto release = registry.find("musik:upc:0123");
    check(release && release->name == "Low" && release->artists == "David Bowie", "releases are registered");
    if (!release) return;
    const catalogue::RegisteredEntity row("musik:upc:0123", *release);
    check(row.text(MusicColumn::Name) == "Low" && row.text(MusicColumn::Artists) == "David Bowie" &&
              row.text(MusicColumn::Date) == "1977" && row.isrc().empty() &&
              row.pageUri() == "bungalow:catalog:musicbrainz:recordings?release=l1",
          "a registered release is shown in full");
    const auto recording = registry.find("musik:isrc:GBAYE7700001");
    check(recording && catalogue::RegisteredEntity("bungalow:isrc:GBAYE7700001", *recording).isrc() ==
                           "GBAYE7700001",
          "a registered recording is resolvable by ISRC");
    registry.record("musicbrainz", service::MusicCatalogueService::Release{"l1", "0123", "Low", "", "", ""});
    check(registry.find("musik:upc:0123")->releaseDate == "1977", "a barer answer blanks nothing");

    int found = 0;
    catalogue::CatalogueLookup lookup(installed, later, service::inlineExecutor(), registry);
    const std::vector<std::string> wanted{"musik:upc:5099749994324", "musik:isrc:USABC1234567",
                                          "https://example.com"};
    lookup.request(wanted, [&found] { ++found; });
    lookup.request(wanted, [&found] { ++found; });
    check(background.size() == 1, "lookups go one at a time");
    runBackground();
    check(found == 0 && !registry.find(wanted[0]), "an unreachable catalogue records nothing");
    web.response = {200, R"({"releases":[{"id":"l9","title":"Found","barcode":"5099749994324"}]})", ""};
    lookup.request(wanted, [&found] { ++found; });
    runBackground();
    check(found == 1 && registry.find(wanted[0]) && registry.find(wanted[0])->name == "Found",
          "a lookup is recorded");
    const std::size_t asked = web.urls.size();
    lookup.request({wanted[1]}, nullptr);
    runBackground();
    check(web.urls.size() == asked, "what no catalogue knows is not asked again");
}

void testLive() {
    musicbrainz::MusicBrainzService service;
    try {
        const auto artists = service.searchArtists("Kraftwerk");
        check(!artists.empty(), "live: artists are found");
        if (artists.empty()) return;
        const auto releases = service.browseReleasesByArtist(artists.front().id, 0, 5);
        check(!releases.empty() && !releases.front().artist.empty(), "live: releases are browsed");
        if (releases.empty()) return;
        const auto recordings = service.browseRecordingsByRelease(releases.front().id, 0, 5);
        check(!recordings.empty(), "live: recordings are browsed");
        std::cout << artists.front().name << " / " << releases.front().title << " / "
                  << (recordings.empty() ? "" : recordings.front().title) << "\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << "\n";
        check(false, "live: MusicBrainz answers");
    }
}

} // namespace

int main(int argc, char** argv) {
    testUris();
    testMusicBrainz();
    testSearchProvider();
    testSeveralProviders();
    testLibrary();
    testStore();
    testViewCacheAndRegistry();
    if (argc > 1 && std::string(argv[1]) == "--live") testLive();
    if (failures) return 1;
    std::cout << "catalogue tests passed\n";
    return 0;
}

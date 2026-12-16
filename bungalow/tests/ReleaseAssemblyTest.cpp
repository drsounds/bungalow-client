// Tests for how a release is put together from the library and the catalogues.

#include "app/catalogue/ArtistAssembly.h"
#include "app/catalogue/EntityStore.h"
#include "app/catalogue/ReleaseAssembly.h"
#include "app/library/EntityLinks.h"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>

using namespace space;
using namespace space::app::catalogue;
using Recording = service::MusicCatalogueService::Recording;
using Release = service::MusicCatalogueService::Release;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << "\n";
        ++failures;
    }
}

SourceTrack track(const std::string& title, const std::string& artist, const std::string& isrc = "", int number = 0) {
    SourceTrack t;
    t.recording.title = title;
    t.recording.artist = artist;
    t.recording.isrc = isrc;
    t.number = number;
    return t;
}

SourceRelease source(const std::string& id, std::vector<SourceTrack> tracks, bool library = false) {
    SourceRelease s;
    s.sourceId = id;
    s.sourceName = id;
    s.library = library;
    s.found = true;
    s.title = "Heroes";
    s.artist = "David Bowie";
    s.tracks = std::move(tracks);
    return s;
}

void testUri() {
    check(upcFromUri("bungalow:upc:0123456789012") == "0123456789012", "bungalow scheme");
    check(upcFromUri("musik:upc:0123456789012") == "0123456789012", "musik scheme");
    check(upcFromUri("bungalow:upc:0123456789012#tracks") == "0123456789012", "a tab hash is not the code");
    check(upcFromUri("bungalow:upc:").empty() && upcFromUri("bungalow:isrc:X").empty(), "not a UPC uri");
}

void testSameTrack() {
    check(sameTrack(track("Heroes", "Bowie", "GB1"), track("Different", "Other", "gb1")), "the same ISRC, whatever it is called");
    check(!sameTrack(track("Heroes", "Bowie", "GB1"), track("Heroes", "Bowie", "GB2")), "other ISRCs are other recordings");
    check(sameTrack(track("Heroes", "David Bowie", "GB1"), track("Heroes (Official Video)", "david bowie")),
          "title and artist when one has no ISRC");
    check(!sameTrack(track("Heroes", "Bowie"), track("Heroes (Live)", "Bowie")), "a live version is another track");
    check(sameTrack(track("Heroes", "Bowie"), track("heroes", "")), "an unknown artist matches");
    check(!sameTrack(track("Heroes", "Bowie"), track("Heroes", "Eno")), "other artists don't");
}

void testMerge() {
    auto library = source("library", {track("Beauty and the Beast", "David Bowie", "ISRC1", 1), track("Joe the Lion", "David Bowie", "", 2)}, true);
    library.tracks[1].trackId = 7;
    library.tracks[1].playUri = "C:/joe.mp3";
    auto brainz = source("musicbrainz", {track("Beauty and the Beast", "David Bowie", "ISRC1"), track("Joe the Lion", "David Bowie"),
                                         track("Heroes", "David Bowie")});
    brainz.tracks[0].recording.durationMs = 214000;
    auto other = source("other", {track("Heroes", "David Bowie")});
    other.title = "";

    // Handed over in another order: the library still goes first.
    const auto release = assembleRelease("123", {brainz, other, library});
    check(release.sources.size() == 3 && release.sources[0].library && release.sources[1].sourceId == "musicbrainz",
          "the library comes first");
    check(release.tracks.size() == 3, "the same songs are one track");
    check(release.tracks[0].title() == "Beauty and the Beast" && release.tracks[0].versions.size() == 2 &&
              release.tracks[0].number == 1,
          "ISRC match");
    check(release.tracks[0].durationMs() == 214000 && release.tracks[0].isrc() == "ISRC1", "details come from whichever source has them");
    check(release.tracks[1].versions.size() == 2 && release.tracks[1].primary().track.trackId == 7, "a library copy is the primary");
    check(release.tracks[2].title() == "Heroes" && release.tracks[2].versions.size() == 2 && release.tracks[2].on(2) &&
              !release.tracks[2].on(0),
          "a track the library lacks, which two catalogues have");
    check(release.tracks[2].number == 3, "numbered in order");
    check(release.title == "Heroes" && release.artist == "David Bowie", "metadata is the first source's that has it");
}

void testEachSourceCountsOnce() {
    // The same song twice on one source (two discs) is two tracks, not one with two copies.
    const auto release = assembleRelease("1", {source("a", {track("Intro", "X"), track("Intro", "X")}),
                                               source("b", {track("Intro", "X")})});
    check(release.tracks.size() == 2 && release.tracks[0].versions.size() == 2 && release.tracks[1].versions.size() == 1,
          "a source's copy counts once");
}

void testExtraTrackKeepsPosition() {
    auto first = source("a", {track("One", "X"), track("Three", "X")});
    auto second = source("b", {track("One", "X"), track("Two", "X"), track("Three", "X")});
    const auto release = assembleRelease("1", {first, second});
    check(release.tracks.size() == 3 && release.tracks[1].title() == "Three" && release.tracks[2].title() == "Two",
          "the first source's order stands; later sources' extras go by position");
}

void testMissingAndFailures() {
    SourceRelease absent = source("gone", {});
    absent.found = false;
    SourceRelease broken = source("down", {});
    broken.sourceName = "Down";
    broken.found = false;
    broken.error = "offline";
    const auto release = assembleRelease("1", {absent, broken, source("a", {track("One", "X")})});
    check(release.sources.size() == 1 && release.sources[0].sourceId == "a", "sources without the release are left out");
    check(release.failures.size() == 1 && release.failures[0] == "Down: offline", "failures are reported");
    check(assembleRelease("1", {absent}).empty(), "nothing found is empty");
}

struct FakeCatalogue : service::MusicCatalogueService {
    std::string getId() const override { return "fake"; }
    std::string getName() const override { return "Fake"; }
    std::vector<Artist> searchArtists(const std::string&) override { return {}; }
    std::vector<Release> searchReleases(const std::string&) override { return {}; }
    std::vector<Recording> searchRecordings(const std::string&) override { return {}; }
    std::optional<Artist> getArtistByIsni(const std::string&) override { return std::nullopt; }
    std::optional<Recording> getRecordingByIsrc(const std::string&) override { return std::nullopt; }
    std::optional<Release> getReleaseByUpc(const std::string& upc) override {
        if (fail) throw std::runtime_error("rate limited");
        if (upc != "123") return std::nullopt;
        Release release;
        release.id = "rel1";
        release.title = "Heroes";
        release.artist = "David Bowie";
        return release;
    }
    std::vector<Recording> browseRecordingsByRelease(const std::string& id, int, int) override {
        asked = id;
        Recording recording;
        recording.title = "Heroes";
        return {recording};
    }
    bool fail = false;
    std::string asked;
};

void testFetch() {
    FakeCatalogue catalogue;
    auto found = fetchSourceRelease(catalogue, "123");
    check(found.found && found.tracks.size() == 1 && catalogue.asked == "rel1" && found.sourceName == "Fake", "a release is looked up and browsed");
    check(!fetchSourceRelease(catalogue, "999").found, "an unknown UPC is not found");
    catalogue.fail = true;
    const auto failed = fetchSourceRelease(catalogue, "123");
    check(!failed.found && failed.error == "rate limited", "a catalogue that can't be asked reports why");
}


SourceRelease copy(const std::string& title, const std::string& upc, const std::string& date, const std::string& id = "") {
    SourceRelease r;
    r.title = title;
    r.upc = upc;
    r.releaseDate = date;
    r.releaseId = id.empty() ? upc : id;
    return r;
}

ArtistSource artistSource(const std::string& id, std::vector<SourceRelease> releases, bool library = false) {
    ArtistSource s;
    s.sourceId = id;
    s.sourceName = id;
    s.library = library;
    s.found = true;
    s.releases = std::move(releases);
    return s;
}

void testArtistUri() {
    auto isni = artistFromUri("bungalow:isni:0000000121032683");
    check(isni && isni->kind == ArtistRef::Isni && isni->value == "0000000121032683", "an ISNI uri");
    check(artistFromUri("musik:isni:local:abc")->value == "local:abc", "the library's own key");
    auto name = artistFromUri("musik:artist:David%20Bowie");
    check(name && name->kind == ArtistRef::Name && name->value == "David Bowie", "a name uri is decoded");
    check(artistFromUri("bungalow:artist:Bj%C3%B6rk")->value == "Björk", "utf-8 names");
    auto mbid = artistFromUri("musik:mbid:5441c29d-3602-4898-b1a1-b77fa23b8e50");
    check(mbid && mbid->kind == ArtistRef::Mbid, "a MusicBrainz id");
    check(artistFromUri("musik:musicbrainz:abc")->kind == ArtistRef::Mbid, "the long form of it");
    check(!artistFromUri("musik:artist:X:release:Y:name:Z"), "a song ref is not an artist page");
    check(!artistFromUri("bungalow:artist:1"), "the entity resolver's numeric id is not either");
    check(!artistFromUri("bungalow:upc:123") && !artistFromUri("musik:artist:"), "other uris");
}

void testLinks() {
    check(links::artistUri("123", "Bowie") == "musik:isni:123", "an ISNI is preferred");
    check(links::artistUri("", "David Bowie") == "musik:artist:David%20Bowie", "a name is encoded");
    check(links::artistUri("", "").empty() && links::releaseUri("").empty(), "nothing to link to");
    check(links::percentDecode(links::percentEncode("A & B/ö")) == "A & B/ö", "encoding round-trips");
    const auto names = links::splitCredit("David Bowie & Brian Eno feat. Iggy Pop, Lou Reed");
    check(names.size() == 4 && names[0] == "David Bowie" && names[1] == "Brian Eno" && names[3] == "Lou Reed",
          "a credit splits into its artists");
    const auto credit = links::creditLinks("Bowie, Eno");
    check(credit.size() == 2 && credit[1].uri == "musik:artist:Eno", "each artist links to their page");
}

void testGroupReleases() {
    auto library = artistSource("library", {copy("Heroes", "111", "1977-10-14"), copy("Low", "222", "1977-01-14")}, true);
    auto brainz = artistSource("musicbrainz", {copy("Heroes", "111", "1977-10-14", "mb1"), copy("Lodger", "333", "1979-05-25"),
                                              copy("Heroes", "999", "1977-10-14", "mb-dup"), copy("Low", "", "", "mb2")});
    auto other = artistSource("other", {copy("Heroes (2017 Remaster)", "444", "2017-01-01")});
    const auto groups = groupReleases({brainz, other, library});
    check(groups.size() == 4, "releases of the same title are one");
    check(groups[0].title == "Heroes (2017 Remaster)" && groups[1].title == "Lodger", "newest first");
    check(groups[2].title == "Heroes" && groups[2].copies.size() == 2 && groups[2].copies[0].library &&
              groups[2].copies[0].sourceId == "library" && groups[2].copies[1].releaseId == "mb1",
          "the library's copy first, a source's first copy only");
    check(groups[3].title == "Low" && groups[3].copies.size() == 2 && groups[3].upc == "222" && groups[3].releaseDate == "1977-01-14",
          "a copy without a UPC joins by title, and the group takes what the first has");

    const auto byUpc = groupReleases({artistSource("a", {copy("Deluxe Edition", "555", "2000")}),
                                      artistSource("b", {copy("Standard", "555", "2000")})});
    check(byUpc.size() == 1 && byUpc[0].copies.size() == 2, "the same UPC is the same release whatever it is called");

    auto missing = artistSource("gone", {copy("Nope", "1", "")});
    missing.found = false;
    check(groupReleases({missing}).empty(), "a source that doesn't know the artist adds nothing");
    check(groupReleases({artistSource("x", {copy("Undated", "7", ""), copy("Dated", "8", "1999")})})[1].title == "Undated",
          "releases without a date come last");
}

void testAssembleGroup() {
    auto library = artistSource("library", {copy("Heroes", "111", "1977")}, true);
    library.releases[0].tracks = {track("Heroes", "Bowie", "", 1)};
    auto brainz = artistSource("musicbrainz", {copy("Heroes", "111", "1977", "mb1")});
    const auto groups = groupReleases({library, brainz});
    const std::vector<SourceTrack> fetched = {track("Heroes", "Bowie"), track("Moss Garden", "Bowie")};
    const auto none = assembleGroup(groups[0], nullptr);
    check(none.tracks.size() == 1 && none.sources.size() == 2, "without the catalogue's tracks only the library's show");
    const auto release = assembleGroup(groups[0], [&](const std::string& key) -> const std::vector<SourceTrack>* {
        return key == "musicbrainz|mb1" ? &fetched : nullptr;
    });
    check(release.tracks.size() == 2 && release.tracks[0].versions.size() == 2 && release.upc == "111",
          "the catalogue's tracks join once they are known");
}

void testCompleteRelease() {
    auto library = artistSource("library", {copy("Heroes", "111", "1977")}, true);
    library.releases[0].tracks = {track("Heroes", "Bowie", "", 1)};
    auto brainz = artistSource("musicbrainz", {copy("Heroes", "111", "1977", "mb1")});
    const auto both = groupReleases({library, brainz})[0];
    const auto alone = groupReleases({brainz})[0];
    const std::set<std::string> askable = {"musicbrainz"};
    Tracklists fetched;

    check(!completeRelease(alone, fetched, askable, true, false), "a release waits for its tracks");
    check(!completeRelease(both, fetched, askable, true, false), "also one the library has some of");
    const auto shown = completeRelease(both, fetched, askable, true, true);
    check(shown && shown->sources.size() == 1, "a shown release stays, without the copy still to come");

    fetched["musicbrainz|mb1"] = {track("Heroes", "Bowie"), track("Moss Garden", "Bowie")};
    const auto complete = completeRelease(both, fetched, askable, true, false);
    check(complete && complete->tracks.size() == 2 && complete->sources.size() == 2, "it shows once they are in");
    check(!completeRelease(both, fetched, askable, false, false), "the library's waits for the catalogues' listings");
    check(completeRelease(alone, fetched, askable, false, false).has_value(), "a catalogue's own does not");

    fetched["musicbrainz|mb1"].clear();
    check(!completeRelease(alone, fetched, askable, true, false), "a release without tracks isn't shown");
    const auto partly = completeRelease(both, fetched, askable, true, false);
    check(partly && partly->sources.size() == 1, "a copy whose tracks couldn't be had is left out");
    check(!completeRelease(alone, {}, {}, true, false), "nor one nobody can be asked about");
}

} // namespace

void testNormalizeUri() {
    check(normalizeUri("bungalow:upc:0 602547-288231#tracks") == "musik:upc:602547288231" &&
              normalizeUri("musik:upc:0602547288231") == "musik:upc:602547288231",
          "a UPC and its EAN-13 are one key");
    check(normalizeUri("musik:isrc:gb-aye-77-00001") == "musik:isrc:GBAYE7700001", "ISRC");
    check(normalizeUri("musik:iswc:T-034.524.680-1") == "musik:iswc:T0345246801", "ISWC");
    check(normalizeUri("bungalow:musicbrainz:AB") == "musik:mbid:ab", "MusicBrainz ids");
    check(normalizeUri("musik:isrc:local:abc") == "musik:isrc:local:abc", "library keys are left alone");
    check(normalizeUri("musik:artist:David%20Bowie") == normalizeUri("musik:artist:david%20bowie"),
          "names as they are compared");
}

void testEntityStore() {
    const auto dir = std::filesystem::temp_directory_path() / "bungalow-entity-store-test";
    std::filesystem::create_directories(dir);
    const std::string path = (dir / "browse.bnk").generic_string();
    std::filesystem::remove(path);
    const std::string uri = "musik:upc:602547288231";

    SourceRelease listed;
    listed.sourceId = "musicbrainz";
    listed.sourceName = "MusicBrainz";
    listed.found = true;
    listed.releaseId = "r1";
    listed.upc = "0602547288231";
    listed.title = "Heroes";
    listed.artist = "David Bowie & Brian Eno";
    listed.coverArt = "http://x/c.jpg";
    ArtistSource answer;
    answer.sourceId = "musicbrainz";
    answer.sourceName = "MusicBrainz";
    answer.found = true;
    answer.artistName = "David Bowie";
    answer.releases = {listed};

    {
        EntityStore store;
        store.open(path);
        check(store.size() == 0 && store.release(uri).empty(), "a new store is empty");

        store.storeArtist("musik:artist:David%20Bowie", answer);
        auto known = store.release("bungalow:upc:602547288231");
        check(known.size() == 1 && known[0].title == "Heroes" && known[0].tracks.empty(),
              "an artist's release preloads the release");
        check(store.releasesByCredit("brian eno").size() == 1, "and stands in for a credited artist");

        SourceTrack t = track("Heroes", "David Bowie", "GB-AYE-77-00001", 3);
        t.recording.id = "rec";
        t.recording.durationMs = 214000;
        SourceRelease full = listed;
        full.tracks = {t};
        full.coverArt.clear();
        store.storeRelease(uri, full);
        known = store.release(uri);
        check(known.size() == 1 && known[0].tracks.size() == 1 && known[0].tracks[0].number == 3 &&
                  known[0].coverArt == "http://x/c.jpg",
              "the full answer updates it, keeping what it leaves out");
        check(store.recording("musik:isrc:GBAYE7700001").size() == 1, "its recordings are entities of their own");
        const auto artist = store.artist("musik:artist:david%20bowie");
        check(artist.size() == 1 && artist[0].releases.size() == 1 && artist[0].releases[0].tracks.size() == 1,
              "the artist sees what the release view learned");

        store.storeArtist("musik:artist:David%20Bowie", answer);
        check(store.release(uri)[0].tracks.size() == 1, "a list doesn't erase tracks");

        SourceRelease failed = listed;
        failed.found = false;
        failed.error = "offline";
        store.storeRelease(uri, failed);
        check(store.release(uri).size() == 1, "an error changes nothing");

        CatalogueResults page;
        page.artists.push_back({"id", "isni", "Bowie"});
        page.releases.push_back({"r2", listed.upc, "Heroes (Remaster)", "David Bowie", "2017", ""});
        page.recordings.push_back(t.recording);
        store.storePage("uri", "musicbrainz", "MusicBrainz", page);
        const auto read = store.page("uri");
        check(read && read->releases.size() == 1 && read->releases[0].title == "Heroes (Remaster)" &&
                  read->artists.size() == 1 && read->recordings.size() == 1,
              "a page reads its own editions");
        check(store.release(uri).size() == 1, "one copy a source");
    }
    {
        EntityStore store;
        store.open(path);
        const auto known = store.release(uri);
        check(known.size() == 1 && known[0].tracks.size() == 1 &&
                  known[0].tracks[0].recording.durationMs == 214000 && known[0].title == "Heroes",
              "a release survives a restart");
        check(store.artist("musik:artist:David%20Bowie").size() == 1, "an artist survives a restart");
        check(store.page("uri") && store.releaseById("musicbrainz", "r1"), "a page survives a restart");

        SourceRelease gone;
        gone.sourceId = "musicbrainz";
        store.storeRelease(uri, gone);
        check(!store.release(uri).empty(), "what a list named stays when not found");
    }
    {
        // A damaged file is no file.
        std::ofstream(path, std::ios::binary | std::ios::trunc) << "BNK1garbage";
        EntityStore store;
        store.open(path);
        check(store.size() == 0, "a damaged file is ignored");
        store.storeListedRelease(listed);
        EntityStore again;
        again.open(path);
        check(!again.release(uri).empty(), "the next save replaces a damaged file");
    }
    {
        EntityStore store;
        for (std::size_t i = 0; i < EntityStore::kMaxPages + 5; ++i)
            store.storePage(std::to_string(i), "s", "S", {});
        check(store.size() == EntityStore::kMaxPages && !store.page("0") &&
                  store.page(std::to_string(EntityStore::kMaxPages + 4)).has_value(),
              "the oldest entries go first");
    }
    std::filesystem::remove_all(dir);
}

int main() {
    testNormalizeUri();
    testEntityStore();
    testUri();
    testSameTrack();
    testMerge();
    testEachSourceCountsOnce();
    testExtraTrackKeepsPosition();
    testMissingAndFailures();
    testFetch();
    testArtistUri();
    testLinks();
    testGroupReleases();
    testAssembleGroup();
    testCompleteRelease();
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all release assembly checks passed\n";
    return 0;
}

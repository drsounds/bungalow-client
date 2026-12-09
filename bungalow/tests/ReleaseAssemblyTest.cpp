// Tests for how a release is put together from the library and the catalogues.

#include "app/catalogue/ReleaseAssembly.h"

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

} // namespace

int main() {
    testUri();
    testSameTrack();
    testMerge();
    testEachSourceCountsOnce();
    testExtraTrackKeepsPosition();
    testMissingAndFailures();
    testFetch();
    if (failures) {
        std::cerr << failures << " check(s) failed\n";
        return 1;
    }
    std::cout << "all release assembly checks passed\n";
    return 0;
}

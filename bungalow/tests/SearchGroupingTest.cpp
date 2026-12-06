// Tests for how search results of different sources are grouped.

#include "search/SearchGrouping.h"
#include "SPDataTransfer.h"

#include <cstdlib>
#include <iostream>

using namespace space::search;

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << "\n";
        ++failures;
    }
}

SearchResult hit(EntityKind kind, const std::string& title, const std::string& source, const std::string& artist = "",
                 const std::string& release = "") {
    SearchResult r;
    r.kind = kind;
    r.title = title;
    r.source = source;
    r.artist = artist;
    r.release = release;
    r.uri = source + ":" + title;
    return r;
}

void testParseTitle() {
    auto p = parseTitle("Artist - Song (Official Video)", true);
    check(p.artist == "Artist" && p.title == "Song" && p.version.empty(), "video decoration and artist prefix");
    p = parseTitle("Song (Radio Edit)");
    check(p.title == "Song" && p.version == "radio edit", "a bracketed version");
    p = parseTitle("Song - Remastered 2011");
    check(p.title == "Song" && p.version == "remastered 2011", "a dash version");
    p = parseTitle("Song (feat. Someone) [Lyrics]");
    check(p.title == "Song" && p.version.empty(), "features and lyrics are not versions");
    p = parseTitle("Song (Intro)");
    check(p.title == "Song (Intro)", "other brackets belong to the title");
    p = parseTitle("A - B", false);
    check(p.title == "A - B" && p.artist.empty(), "no artist prefix unless asked");
}

void testKeys() {
    check(normalizeName("The Beatles") == "beatles", "leading the");
    check(normalizeName("Simon & Garfunkel") == "simon and garfunkel", "ampersand");
    check(artistKey("B & A feat. C") == artistKey("a, c, b"), "artist credits compare as sets");
    check(artistKey("A") != artistKey("B"), "different artists differ");
}

void testSongs() {
    const auto groups = groupResults({
        hit(EntityKind::Track, "Song", "Library", "Band", "Album"),
        hit(EntityKind::Recording, "Song", "Library", "Band"),
        hit(EntityKind::Video, "Band - Song (Official Video)", "YouTube"),
        hit(EntityKind::Video, "Band - Song (Live)", "YouTube"),
        hit(EntityKind::Track, "Song", "Other", "Another band"),
    });
    check(groups.size() == 3, "same song merges, other version and other artist stay apart");
    check(groups[0].kind == EntityKind::Recording && groups[0].hits.size() == 2, "a merged song is a song");
    check(groups[0].primary().source == "Library" && groups[0].primary().kind == EntityKind::Track,
          "the library track is the primary hit; its recording is folded in");
    check(groups[0].sources == "Library, YouTube", "sources are listed once");
}

void testReleaseDisambiguates() {
    const auto groups = groupResults({
        hit(EntityKind::Track, "Song", "A", "Band", "Album One"),
        hit(EntityKind::Track, "Song", "B", "Band", "Album Two"),
        hit(EntityKind::Track, "Song", "C", "Band"),
    });
    check(groups.size() == 2 && groups[0].hits.size() == 2, "different releases keep songs apart; none joins the first");
}

void testOthers() {
    SearchResult notice = hit(EntityKind::Video, "Searching YouTube...", "YouTube");
    notice.uri.clear();
    SearchResult notice2 = notice;
    const auto groups = groupResults({
        hit(EntityKind::Artist, "The Band", "Library"),
        hit(EntityKind::Artist, "Band", "Spotify"),
        hit(EntityKind::Release, "Album", "Library", "Band"),
        hit(EntityKind::Release, "Album", "Spotify", "Band"),
        hit(EntityKind::Release, "Album", "Spotify2", "Someone"),
        notice, notice2,
    });
    // Artists, releases, a different release, two notices.
    check(groups.size() == 5, "artists and releases merge by name; notices never do");
    check(groups[0].kind == EntityKind::Artist && groups[0].hits.size() == 2, "artist sections come first");
    check(groups[1].kind == EntityKind::Release && groups[1].hits.size() == 2, "same release merges");
}

void testDataTransfer() {
    space::SPDataTransfer data;
    data.uris = {"musik:isrc:A", "https://www.youtube.com/watch?v=aaaaaaaaaaa"};
    check(data.toText() == "musik:isrc:A\nhttps://www.youtube.com/watch?v=aaaaaaaaaaa", "uris as text");
    const auto read = space::SPDataTransfer::fromText("  musik:isrc:A \r\n\r\n\thttps://youtu.be/x\n  \n");
    check(read.uris.size() == 2 && read.uris[0] == "musik:isrc:A" && read.uris[1] == "https://youtu.be/x",
          "text as uris: any line ending, blanks dropped");
    check(space::SPDataTransfer::fromText(" \n ").empty(), "blank text holds no uris");
}

} // namespace

int main() {
    testDataTransfer();
    testParseTitle();
    testKeys();
    testSongs();
    testReleaseDisambiguates();
    testOthers();
    if (failures) return EXIT_FAILURE;
    std::cout << "search grouping tests passed\n";
    return EXIT_SUCCESS;
}

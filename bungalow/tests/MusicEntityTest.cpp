// The entities MusicEntityRepository loads through the ORM models must list
// the same rows, in the same order, as the Database's joined SQL queries.

#include "Database.h"
#include "app/library/MusicEntityRepository.h"
#include "app/playlist/PlaylistItemRow.h"
#include "models/SPDBConnection.h"
#include "models/SPPlayable.h"
#include "models/SPPlayableTrack.h"

#include <filesystem>
#include <iostream>
#include <string>
#include <vector>

using space::MusicColumn;
using space::MusicEntityRepository;
using space::app::PlaylistItemRow;
using space::app::UnresolvedEntity;

namespace {

int failures = 0;

void expect(const std::string& actual, const std::string& expected, const std::string& what) {
    if (actual == expected) return;
    std::cerr << what << ":\n  expected \"" << expected << "\"\n  got      \"" << actual << "\"\n";
    ++failures;
}

std::string describe(const std::vector<Database::TrackRow>& rows) {
    std::string out;
    for (const auto& t : rows)
        out += std::to_string(t.id) + "|" + (t.number > 0 ? std::to_string(t.number) : "") + "|" +
               t.isrc + "|" + t.name + "|" + t.version + "|" + t.artists + "|" + t.upc + "|" +
               t.releaseName + "|" + t.labelName + "|" + t.playUri + "|" + (t.saved ? "Yes" : "") + "\n";
    return out;
}

std::string describe(const MusicEntityRepository::Tracks& tracks) {
    std::string out;
    for (const auto& t : tracks)
        out += t->id() + "|" + t->text(MusicColumn::Number) + "|" + t->isrc() + "|" +
               t->text(MusicColumn::Name) + "|" + t->text(MusicColumn::Version) + "|" +
               t->text(MusicColumn::Artists) + "|" + (t->release() ? t->release()->upc : "") + "|" +
               t->text(MusicColumn::Release) + "|" + t->text(MusicColumn::Label) + "|" +
               t->playUri() + "|" + t->text(MusicColumn::Saved) + "\n";
    return out;
}

std::string describe(const std::vector<Database::ReleaseSummary>& rows) {
    std::string out;
    for (const auto& r : rows)
        out += r.release.upc + "|" + r.release.name + "|" + r.release.releaseDate + "|" +
               r.artists + "|" + std::to_string(r.trackCount) + "\n";
    return out;
}

std::string describe(const MusicEntityRepository::Releases& releases) {
    std::string out;
    for (const auto& r : releases)
        out += r->id() + "|" + r->text(MusicColumn::Name) + "|" + r->text(MusicColumn::Date) + "|" +
               r->text(MusicColumn::Artists) + "|" + r->text(MusicColumn::TrackCount) + "\n";
    return out;
}
void addPlayable(Database& db, int64_t trackId, const std::string& uri) {
    SPDBConnection conn(db);
    SPPlayable playable(uri);
    playable.save(conn);
    SPPlayableTrack(playable.id, trackId).save(conn);
}

} // namespace

int main() {
    const auto path = (std::filesystem::temp_directory_path() / "bungalow-music-entity-test.db").string();
    std::filesystem::remove(path);
    {
        Database db(path);

        db.upsertArtist("isni-abba", "abba");
        db.upsertArtist("isni-beatles", "Beatles");
        db.upsertArtist("local:cher", "Cher");
        db.upsertArtist("isni-nobody", "aardvark");

        db.upsertRecording("isrc-1", "Waterloo", "");
        db.upsertRecording("isrc-2", "help!", "Mono");
        db.upsertRecording("isrc-3", "Believe", "");
        db.upsertRecording("isrc-4", "Duet", "Live");
        db.upsertRecording("isrc-5", "Uncredited", "");

        db.upsertRelease("upc-a", "Zebra Hits", "1999-01-01");
        db.upsertRelease("upc-b", "alpha Songs", "1974-03-04");
        db.upsertRelease("upc-c", "Middle", "");

        db.setRecordingArtists("isrc-1", {{"isni-abba", "", true, 0}});
        db.setRecordingArtists("isrc-2", {{"isni-beatles", "", true, 0}});
        db.setRecordingArtists("isrc-3", {{"local:cher", "", true, 0}});
        // Credit order is by number, not by name.
        db.setRecordingArtists("isrc-4", {{"local:cher", "", true, 0}, {"isni-abba", "", false, 1}});
        db.setReleaseArtists("upc-a", {{"isni-beatles", "", true, 0}, {"isni-abba", "", false, 1}});
        db.setReleaseArtists("upc-b", {{"isni-abba", "", true, 0}});

        const int64_t waterlooOnAlpha = db.upsertTrack("isrc-1", "upc-b");
        const int64_t waterlooOnZebra = db.upsertTrack("isrc-1", "upc-a");
        const int64_t helpOnZebra     = db.upsertTrack("isrc-2", "upc-a");
        const int64_t believeLoose    = db.upsertTrack("isrc-3", "");
        const int64_t duetOnZebra     = db.upsertTrack("isrc-4", "upc-a");
        const int64_t duetOnMiddle    = db.upsertTrack("isrc-4", "upc-c");
        const int64_t duetLoose       = db.upsertTrack("isrc-4", "");
        db.upsertTrack("isrc-5", "upc-c");

        // Labels: upc-a is on one, upc-b on another; upc-c and the loose
        // tracks carry none. upsertLabel merges case-insensitively.
        const int64_t zebraLabel   = db.upsertLabel("Parlophone");
        const int64_t alphaLabel   = db.upsertLabel("Apple Records");
        const int64_t parlophoneId = db.upsertLabel("parlophone");
        expect(std::to_string(parlophoneId), std::to_string(zebraLabel), "a label resolves to the same id in any case");
        db.upsertRelease("upc-a", "Zebra Hits", "1999-01-01", zebraLabel);
        db.upsertRelease("upc-b", "alpha Songs", "1974-03-04", alphaLabel);
        db.upsertRelease("upc-c", "Middle", "");

        // Numbered tracks come first in number order; unnumbered ones follow as inserted.
        db.setTrackNumber(helpOnZebra, 1);
        db.setTrackNumber(duetOnZebra, 2);
        db.setTrackNumber(waterlooOnAlpha, 3);

        addPlayable(db, waterlooOnZebra, "file:///waterloo.mp3");
        addPlayable(db, duetOnMiddle, "file:///duet-first.mp3");
        addPlayable(db, duetOnMiddle, "file:///duet-second.mp3");
        addPlayable(db, believeLoose, "file:///believe.mp3");

        db.ensureSave(waterlooOnAlpha);
        db.ensureSave(duetLoose);
        db.ensureSave(helpOnZebra);
        db.removeSave(helpOnZebra);

        const MusicEntityRepository library(db);

        // ── Track lists ──────────────────────────────────────────────────────
        expect(describe(library.tracks()), describe(db.getAllTracks()), "all tracks");
        for (const char* upc : {"upc-a", "upc-b", "upc-c", "upc-missing"})
            expect(describe(library.tracksForRelease(upc)), describe(db.getTracksForRelease(upc)),
                   std::string("tracks for release ") + upc);
        for (const char* isni : {"isni-abba", "isni-beatles", "local:cher", "isni-nobody"})
            expect(describe(library.tracksForArtist(isni)), describe(db.getTracksForArtist(isni)),
                   std::string("tracks for artist ") + isni);
        for (const char* isrc : {"isrc-1", "isrc-3", "isrc-4", "isrc-5", "isrc-missing"})
            expect(describe(library.tracksForRecording(isrc)), describe(db.getTracksForRecording(isrc)),
                   std::string("tracks for recording ") + isrc);

        // ── Release lists ────────────────────────────────────────────────────
        expect(describe(library.releases()), describe(db.getReleaseSummaries()), "releases");
        for (const char* isni : {"isni-abba", "isni-beatles", "local:cher", "isni-nobody"})
            expect(describe(library.releasesForArtist(isni)), describe(db.getReleasesForArtist(isni)),
                   std::string("releases for artist ") + isni);

        // ── Labels ───────────────────────────────────────────────────────────
        std::string expected, actual;
        for (const auto& l : db.getLabelSummaries())
            expected += std::to_string(l.label.id) + "|" + l.label.name + "|" +
                        std::to_string(l.releaseCount) + "|" + std::to_string(l.trackCount) + "\n";
        for (const auto& l : library.labels())
            actual += l->id() + "|" + l->text(MusicColumn::Name) + "|" +
                      l->text(MusicColumn::ReleaseCount) + "|" + l->text(MusicColumn::TrackCount) + "\n";
        expect(actual, expected, "labels");

        expect(describe(library.releasesForLabel(zebraLabel)), describe(db.getReleasesForLabel(zebraLabel)),
               "releases for the zebra label");
        expect(describe(library.tracksForLabel(zebraLabel)), describe(db.getTracksForLabel(zebraLabel)),
               "tracks for the zebra label");
        expect(describe(library.tracksForLabel(alphaLabel)), describe(db.getTracksForLabel(alphaLabel)),
               "tracks for the alpha label");
        expect(describe(library.tracksForLabel(987654)), describe(db.getTracksForLabel(987654)),
               "tracks for a missing label");
        const auto parlophone = library.label(zebraLabel);
        expect(parlophone ? parlophone->name() : "", "Parlophone", "the label page is found by id");
        expect(library.label(987654) ? "found" : "none", "none", "missing label");

        // Tracks carry their release's label; tracks without one show none.
        const auto zebraTracks = library.tracksForRelease("upc-a");
        expect(zebraTracks.empty() ? "?" : zebraTracks.front()->text(MusicColumn::Label),
               "Parlophone", "a track's label column");
        const auto looseTracks = library.tracksForRecording("isrc-3");
        expect(looseTracks.size() == 1 && looseTracks[0]->label() == nullptr ? "none" : "some",
               "none", "a track without a release has no label");

        // ── Artists ──────────────────────────────────────────────────────────
        expected.clear();
        actual.clear();
        for (const auto& a : db.getArtistSummaries())
            expected += a.artist.isni + "|" + a.artist.name + "|" +
                        std::to_string(a.recordingCount) + "|" + std::to_string(a.releaseCount) + "\n";
        for (const auto& a : library.artists())
            actual += a->id() + "|" + a->text(MusicColumn::Name) + "|" +
                      a->text(MusicColumn::RecordingCount) + "|" + a->text(MusicColumn::ReleaseCount) + "\n";
        expect(actual, expected, "artists");

        // ── Recordings ───────────────────────────────────────────────────────
        expected.clear();
        actual.clear();
        for (const auto& r : db.getRecordingSummaries())
            expected += r.recording.isrc + "|" + r.recording.name + "|" + r.recording.version + "|" +
                        r.artists + "\n";
        for (const auto& r : library.recordings())
            actual += r->id() + "|" + r->text(MusicColumn::Name) + "|" + r->text(MusicColumn::Version) +
                      "|" + r->text(MusicColumn::Artists) + "\n";
        expect(actual, expected, "recordings");

        // A recording plays through the first of its tracks that has a playable.
        const auto duet = library.recording("isrc-4");
        expect(duet ? duet->playUri() : "", "file:///duet-first.mp3", "recording plays through its track");
        expect(duet ? std::to_string(duet->trackId()) : "", std::to_string(duetOnMiddle),
               "recording's playing track");
        const auto help = library.recording("isrc-2");
        expect(help && !help->isPlayable() ? "greyed" : "enabled", "greyed", "recording without a playable");
        for (const auto& r : library.recordings())
            if (r->id() == "isrc-4")
                expect(r->playUri(), "file:///duet-first.mp3", "listed recording plays through its track");

        // ── What each kind of entity answers ─────────────────────────────────
        const auto cher = library.artist("local:cher");
        expect(cher ? cher->text(MusicColumn::Isni) : "?", "", "generated ids are not shown");
        expect(cher ? cher->uri() : "", "musik:isni:local:cher", "artist uri");
        expect(cher && cher->isPlayable() ? "enabled" : "greyed", "enabled", "artist rows open a page");
        expect(library.artist("isni-missing") ? "found" : "none", "none", "missing artist");

        const auto loose = library.tracksForRecording("isrc-3");
        expect(loose.size() == 1 ? loose[0]->text(MusicColumn::Appearance) : "", "(no release)",
               "track without a release");
        expect(loose.size() == 1 && loose[0]->track().recording == &loose[0]->recording() ? "wired" : "loose",
               "wired", "track model points at its recording");
        expect(loose.size() == 1 ? loose[0]->uri() : "", "musik:isrc:isrc-3", "track uri");

        // ── Playlist items wrap any kind of entity ───────────────────────────
        if (loose.size() == 1) {
            const PlaylistItemRow item(4, loose[0]);
            expect(item.uri(), "musik:isrc:isrc-3", "a playlist item is stored as its entity's uri");
            expect(item.text(MusicColumn::Number), "5", "a playlist item is numbered by its position");
            expect(item.text(MusicColumn::Name), "Believe", "a playlist item is named by its entity");
            expect(item.text(MusicColumn::Artists), "Cher", "a playlist item shows its entity's artists");
            expect(item.playUri(), "file:///believe.mp3", "a playlist item plays its entity");
            expect(item.isPlayable() ? "enabled" : "greyed", "enabled", "a playable playlist item");
        }
        const PlaylistItemRow releaseItem(0, library.release("upc-b"));
        expect(releaseItem.uri(), "musik:upc:upc-b", "a release in a playlist");
        expect(releaseItem.text(MusicColumn::Name), "alpha Songs", "a release in a playlist is named");
        expect(releaseItem.isPlayable() ? "enabled" : "greyed", "greyed", "a release in a playlist does not play");
        const PlaylistItemRow recordingRef(2, std::make_shared<UnresolvedEntity>("musik:isrc:XX1", "XX1", "", "XX1"));
        expect(recordingRef.isrc(), "XX1", "a recording ref resolves by its ISRC");
        expect(recordingRef.isResolvable() ? "yes" : "no", "yes", "a recording ref can be looked up");
        const PlaylistItemRow nameRef(3, std::make_shared<UnresolvedEntity>("musik:artist:a", "Song", "Band", "", true));
        expect(nameRef.isResolvable() && nameRef.isrc().empty() ? "yes" : "no", "yes", "a name ref resolves by its metadata");
        expect(nameRef.artistNames(), "Band", "a name ref keeps its artist");
        const PlaylistItemRow unknown(1, std::make_shared<UnresolvedEntity>("other:thing:1", "Thing"));
        expect(unknown.isResolvable() ? "yes" : "no", "no", "an unknown ref is not looked up");
        expect(unknown.uri(), "other:thing:1", "an unresolved playlist item keeps its uri");
        expect(unknown.text(MusicColumn::Name), "Thing", "an unresolved playlist item is named");
        expect(unknown.text(MusicColumn::Version), "", "an unresolved playlist item has no music columns");
    }
    {
        // A delete can be taken back: the cascades' junction rows (credits,
        // saves) and a release's links to its tracks come back with it.
        Database db(path);
        const auto state = [&db] {
            std::string out = describe(db.getAllTracks());
            for (const auto& r : db.getReleaseSummaries()) out += "R:" + r.release.upc + "|" + r.artists + "\n";
            return out;
        };
        const std::string before = state();

        auto snapshot = db.snapshotLibrary();
        expect(snapshot ? "ok" : "null", "ok", "a library snapshot is taken");
        db.deleteRelease("upc-a");
        expect(state() == before ? "same" : "changed", "changed", "deleting a release changes the library");
        expect(db.restoreLibrary(*snapshot) ? "ok" : "failed", "ok", "restoring a deleted release");
        expect(state(), before, "undo of a release delete puts back its credits and track links");

        snapshot = db.snapshotLibrary();
        db.deleteRecording("isrc-4");
        db.deleteArtist("isni-abba");
        expect(db.restoreLibrary(*snapshot) ? "ok" : "failed", "ok", "restoring a deleted recording and artist");
        expect(state(), before, "undo of a recording and artist delete");

        // Deleting a label detaches its releases; a snapshot puts the link back.
        snapshot = db.snapshotLibrary();
        const Database::ReleaseRecord withLabel = db.getRelease("upc-a");
        db.deleteLabel(withLabel.labelId);
        expect(db.getRelease("upc-a").labelId == 0 ? "detached" : "kept", "detached",
               "deleting a label detaches its releases");
        expect(db.restoreLibrary(*snapshot) ? "ok" : "failed", "ok", "restoring a deleted label");
        expect(db.getRelease("upc-a").labelId == withLabel.labelId ? "relinked" : "lost", "relinked",
               "undo of a label delete puts the release's label back");

        // Rows added after the snapshot stay.
        snapshot = db.snapshotLibrary();
        db.deleteRecording("isrc-1");
        db.upsertRecording("isrc-new", "Newcomer", "");
        db.upsertTrack("isrc-new", "");
        db.restoreLibrary(*snapshot);
        expect(db.getTracksForRecording("isrc-new").size() == 1 ? "kept" : "lost", "kept",
               "a restore leaves what was added since");
        expect(db.getTracksForRecording("isrc-1").size() == 2 ? "back" : "missing", "back",
               "a restore brings the recording's tracks back");
        snapshot.reset();   // drops the copy
    }
    std::filesystem::remove(path);

    if (failures == 0) std::cout << "All music entity tests passed\n";
    return failures == 0 ? 0 : 1;
}

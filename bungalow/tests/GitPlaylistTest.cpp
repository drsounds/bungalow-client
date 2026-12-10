// GitPlaylistService against repositories in folders: each user's playlist
// host is a folder of bare repositories, so the test needs no network. It
// covers creating and sending a playlist, opening someone else's, two devices
// changing the same playlist (the merge), forking, history, snapshots and
// receiving revisions; and that GitHubPlaylistService claims github.com.

#include "playlist/git/GitHubPlaylistService.h"
#include "playlist/git/GitPlaylistService.h"
#include "playlist/git/GitPlaylistUri.h"

#include <chrono>
#include <filesystem>
#include <iostream>
#include <memory>
#include <string>
#include <vector>

using namespace space::playlist;
using space::service::PlaylistService;
namespace fs = std::filesystem;

namespace {

int failures = 0;

void check(bool condition, const std::string& what) {
    if (condition) return;
    ++failures;
    std::cerr << "FAILED: " << what << "\n";
}

void expect(const std::string& actual, const std::string& expected, const std::string& what) {
    if (actual == expected) return;
    ++failures;
    std::cerr << "FAILED: " << what << ": expected \"" << expected << "\", got \"" << actual << "\"\n";
}

template <typename F>
std::string thrown(F&& f) {
    try {
        f();
    } catch (const std::exception& e) {
        return e.what()[0] ? e.what() : "(empty)";
    }
    return {};
}

std::string order(const std::optional<Playlist>& p) {
    if (!p) return "(none)";
    std::string out;
    for (const auto& item : p->items) out += (out.empty() ? "" : ",") + item.uri;
    return out;
}

std::string slashes(const fs::path& path) {
    std::string s = path.u8string();
    for (auto& c : s)
        if (c == '\\') c = '/';
    return s;
}

void removeAll(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return;
    // git makes its object files read-only.
    for (const auto& entry : fs::recursive_directory_iterator(path, ec))
        fs::permissions(entry.path(), fs::perms::owner_write, fs::perm_options::add, ec);
    fs::remove_all(path, ec);
}

/// One user on one device: a cache of clones and a folder as playlist host.
std::unique_ptr<GitPlaylistService> device(const fs::path& root, const std::string& name, const fs::path& host) {
    GitPlaylistService::Config config;
    config.cacheDir = root / ("cache-" + name);
    const std::string base = slashes(host);
    config.base = [base] { return base; };
    config.owner = [name] { return name; };
    return std::make_unique<GitPlaylistService>(config);
}

std::vector<std::string> refs(std::initializer_list<const char*> uris) { return {uris.begin(), uris.end()}; }

void testCreateAndSend(GitPlaylistService& alice, const fs::path& aliceHost, std::string& uri) {
    expect(thrown([] {
               GitPlaylistService::Config config;
               config.cacheDir = fs::temp_directory_path() / "unused";
               GitPlaylistService none(config);
               none.createPlaylist("X");
           }).empty() ? "no error" : "error",
           "error", "creating without a host is refused");

    uri = alice.createPlaylist("Road Trip");
    check(GitPlaylistUri::isGitPlaylistUri(uri), "createPlaylist returns a git playlist URI");
    expect(GitPlaylistUri::remoteUrl(uri).value_or(""), slashes(aliceHost) + "/road-trip.git", "repository under the base");
    check(alice.matchUri(uri) == 1, "the git service takes git playlist URIs");
    check(alice.matchUri("musik:playlist:local:1") == 0, "and no others");
    check(alice.isVersioned(), "git playlists are versioned");

    auto playlist = alice.getPlaylist(uri);
    check(playlist && playlist->name == "Road Trip", "the new playlist has its name");
    check(playlist && playlist->owner == "alice", "and its owner");
    check(alice.can(uri, PlaylistService::Write), "the user may change their own playlist");

    alice.insertRefs(uri, 0, refs({"bungalow:track:a", "bungalow:track:b", "bungalow:track:c"}));
    expect(order(alice.getPlaylist(uri)), "bungalow:track:a,bungalow:track:b,bungalow:track:c", "items inserted");

    // Not sent yet: the repository is made on the first sync.
    check(!fs::exists(aliceHost / "road-trip.git"), "nothing is sent before sync");
    expect(thrown([&] { alice.sync(uri); }), "", "the first sync sends the playlist");
    check(fs::exists(aliceHost / "road-trip.git" / "HEAD"), "sync made the repository in the folder");
    check(!alice.sync(uri), "a second sync finds nothing new");

    const auto own = alice.getPlaylists();
    check(own.size() == 1 && own[0].uri == uri, "getPlaylists lists the user's playlist");

    // A second playlist by the same name gets a repository of its own.
    const std::string second = alice.createPlaylist("Road Trip");
    check(second != uri, "the same name twice makes two playlists");
    alice.deletePlaylist(second);
    check(!alice.getPlaylist(second), "deleting forgets the clone");
}

void testSubscribe(GitPlaylistService& bob, const std::string& uri) {
    check(!bob.getPlaylist(uri), "someone else's playlist isn't here before sync");
    check(bob.sync(uri), "the first sync fetches it");
    expect(order(bob.getPlaylist(uri)), "bungalow:track:a,bungalow:track:b,bungalow:track:c", "and it reads the same");
    check(bob.can(uri, PlaylistService::Read), "it can be read");
    check(!bob.can(uri, PlaylistService::Write), "but not changed");
    check(bob.can(uri, PlaylistService::Fork), "only forked");
    check(!thrown([&] { bob.insertRefs(uri, 0, refs({"bungalow:track:x"})); }).empty(), "changing it is refused");
    check(bob.getPlaylists().empty(), "a subscription isn't one of the user's own playlists");
}

void testTwoDevices(GitPlaylistService& alice, GitPlaylistService& laptop, GitPlaylistService& bob,
                    const std::string& uri) {
    check(laptop.sync(uri), "the second device fetches the playlist");
    check(laptop.can(uri, PlaylistService::Write), "the second device may change it: it is under the user's base");

    // Both change it at once: one adds at the end and renames, the other
    // removes the first track and moves the last to the front.
    alice.insertRefs(uri, 3, refs({"bungalow:track:d"}));
    alice.rename(uri, "Road Trip 2026");
    laptop.removeRows(uri, {0});
    laptop.moveRows(uri, {1}, 0);
    expect(order(laptop.getPlaylist(uri)), "bungalow:track:c,bungalow:track:b", "the laptop's own change");

    expect(thrown([&] { alice.sync(uri); }), "", "the first device sends its change");
    expect(thrown([&] { laptop.sync(uri); }), "", "the second merges and sends");
    expect(thrown([&] { alice.sync(uri); }), "", "the first fetches the merge");

    const std::string merged = "bungalow:track:c,bungalow:track:b,bungalow:track:d";
    expect(order(laptop.getPlaylist(uri)), merged, "the merge has both changes");
    expect(order(alice.getPlaylist(uri)), merged, "and both devices agree");
    expect(alice.getPlaylist(uri)->name, "Road Trip 2026", "the rename survives the merge");
    expect(alice.getHead(uri), laptop.getHead(uri), "both devices are at the same revision");

    check(bob.sync(uri), "a subscriber pulls the new revisions");
    expect(order(bob.getPlaylist(uri)), merged, "and sees the merge");
}

void testHistory(GitPlaylistService& alice, const std::string& uri) {
    const auto revisions = alice.getRevisions(uri);
    check(revisions.size() >= 5, "the history has every revision");
    if (revisions.empty()) return;
    expect(revisions.front().id, alice.getHead(uri), "newest first");
    check(revisions.front().parents.size() == 2, "the newest is the merge");
    check(revisions.back().parents.empty(), "the oldest is the first commit");
    expect(revisions.back().message, "Create playlist \"Road Trip\"", "the first commit's message");

    // The revision that inserted a, b, c carries that as its change.
    const auto& inserted = revisions[revisions.size() - 2];
    check(inserted.changes.size() == 1 && inserted.changes[0].kind == PlaylistChange::Kind::Insert &&
              inserted.changes[0].items.size() == 3,
          "a revision's changes are its diff from its parent");

    expect(order(alice.getSnapshot(uri, inserted.id)), "bungalow:track:a,bungalow:track:b,bungalow:track:c",
           "a snapshot is the playlist as it was");
    expect(order(alice.getSnapshot(uri, revisions.back().id)), "", "the first revision is empty");
    check(!alice.getSnapshot(uri, "0123456789abcdef0123456789abcdef01234567"), "an unknown revision has no snapshot");

    const auto since = alice.getRevisions(uri, inserted.id);
    check(since.size() == revisions.size() - 2, "revisions since one stop before it");
    check(alice.getRevisions(uri, "", 2).size() == 2, "limit caps the revisions");

    // Revisions made elsewhere (an event-sourced peer), replayed on top.
    PlaylistRevision remote;
    remote.author = "Carol";
    remote.timestamp = 1700000000;
    remote.message = "Carol's pick";
    remote.changes.push_back(PlaylistChange::insert(0, {PlaylistItem("bungalow:track:e")}));
    PlaylistRevision stale;
    stale.author = "Carol";
    stale.timestamp = 1700000100;
    // Made on a longer playlist: removes b from a row that is gone now, so it
    // is replayed by finding b.
    PlaylistChange removeB = PlaylistChange::remove(5, 1);
    removeB.items = {PlaylistItem("bungalow:track:b")};
    stale.changes.push_back(removeB);
    const std::string head = alice.receiveRevisions(uri, {remote, stale});
    expect(head, alice.getHead(uri), "receiveRevisions returns the new head");
    expect(order(alice.getPlaylist(uri)), "bungalow:track:e,bungalow:track:c,bungalow:track:d",
           "received revisions are replayed where their items are now");
    const auto latest = alice.getRevisions(uri, "", 2);
    check(latest.size() == 2 && latest[1].author == "Carol" && latest[1].message == "Carol's pick" &&
              latest[1].timestamp == 1700000000,
          "received revisions keep their author, message and time");
    expect(thrown([&] { alice.sync(uri); }), "", "received revisions are sent like any other");
}

void testFork(GitPlaylistService& bob, GitPlaylistService& alice, const fs::path& bobHost, const std::string& uri) {
    std::string fork;
    expect(thrown([&] { fork = bob.forkPlaylist(uri); }), "", "forking");
    expect(GitPlaylistUri::remoteUrl(fork).value_or(""), slashes(bobHost) + "/road-trip.git", "the fork is under the base");
    check(fs::exists(bobHost / "road-trip.git" / "HEAD"), "forking sends the fork to its repository");
    expect(bob.upstreamOf(fork), uri, "the fork knows where it came from");
    expect(bob.upstreamOf(uri), "", "the original isn't a fork");
    check(bob.can(fork, PlaylistService::Write), "the fork is the user's to change");
    expect(order(bob.getPlaylist(fork)), order(bob.getPlaylist(uri)), "the fork starts as the original");
    check(bob.getRevisions(fork).size() == bob.getRevisions(uri).size(), "with its history");
    expect(bob.forkPlaylist(uri), fork, "forking again gives the same fork");

    bob.insertRefs(fork, 99, refs({"bungalow:track:z"}));
    expect(thrown([&] { bob.sync(fork); }), "", "the fork's changes are sent");
    // A folder takes no pull requests; the error says whom to ask.
    const std::string error = thrown([&] { bob.requestMerge(fork, "More tracks", ""); });
    check(error.find("pull") != std::string::npos, "a folder can't take a merge request: " + error);
    check(!thrown([&] { bob.requestMerge(uri, "x", ""); }).empty(), "only a fork can be proposed");

    // The owner can pull from the fork as from any repository.
    check(alice.sync(fork), "the owner can open the fork");
    check(!alice.can(fork, PlaylistService::Write), "but not change it");
    expect(order(alice.getPlaylist(fork)).substr(order(alice.getPlaylist(fork)).rfind(',') + 1), "bungalow:track:z",
           "and sees its changes");
}

void testGitHubClaimsItsHost(const fs::path& root) {
    GitPlaylistService::Config config;
    config.cacheDir = root / "cache-github";
    config.base = [] { return std::string("git@github.com:alice"); };
    GitHubPlaylistService github(config);
    GitPlaylistService generic(config);

    const std::string ssh = GitPlaylistUri::make("git@github.com:bob/mix.git");
    const std::string https = GitPlaylistUri::make("https://github.com/bob/mix.git");
    const std::string other = GitPlaylistUri::make("https://git.example.org/bob/mix.git");
    check(github.matchUri(ssh) > generic.matchUri(ssh), "GitHub outranks the generic service for github.com over SSH");
    check(github.matchUri(https) > generic.matchUri(https), "and over HTTPS");
    check(github.matchUri(other) == 0, "but leaves other hosts alone");
    check(generic.matchUri(other) == 1, "to the generic service");
    check((github.getFeatures() & PlaylistService::MergeRequests) != 0, "GitHub takes pull requests");
    check((generic.getFeatures() & PlaylistService::MergeRequests) == 0, "a generic host doesn't");
    check(github.can(GitPlaylistUri::make("git@github.com:alice/mine.git"), PlaylistService::Write),
          "a repository under the base is the user's");
    check(!github.can(ssh, PlaylistService::Write), "someone else's isn't");
}

} // namespace

int main() {
    const fs::path root = fs::temp_directory_path() /
                          ("bungalow-git-playlist-test-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    const fs::path aliceHost = root / "alice-host";
    const fs::path bobHost = root / "bob-host";
    {
        auto alice = device(root, "alice", aliceHost);
        auto laptop = device(root, "alice-laptop", aliceHost);
        auto bob = device(root, "bob", bobHost);

        std::string uri;
        testCreateAndSend(*alice, aliceHost, uri);
        if (!uri.empty() && failures == 0) {
            testSubscribe(*bob, uri);
            testTwoDevices(*alice, *laptop, *bob, uri);
            testHistory(*alice, uri);
            bob->sync(uri);
            testFork(*bob, *alice, bobHost, uri);
        }
        testGitHubClaimsItsHost(root);
    }
    removeAll(root);
    if (failures == 0) std::cout << "All git playlist tests passed\n";
    return failures == 0 ? 0 : 1;
}

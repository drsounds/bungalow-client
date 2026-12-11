// RadiclePlaylistService against a stand-in Radicle network. The `rad`
// commands are simulated (identity, init, delegates, seeding, syncing,
// patches); every `git` command is run for real, with the rad:// URLs it
// names mapped to bare repositories standing in for the node's storage: one
// per repository for its canonical branches and one per peer's namespace.
// The peers share that storage, as if gossip were instant.
//
// Covers rad: URLs, publishing a playlist (rad init), subscribing, the
// delegate learning they may write, two devices merging, forking into a
// namespace, opening a patch, working offline, and Radicle missing.

#include "playlist/git/GitPlaylistService.h"
#include "playlist/git/GitPlaylistUri.h"
#include "playlist/git/RadiclePlaylistService.h"
#include "service/Process.h"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace space::playlist;
using space::service::PlaylistService;
using space::service::ProcessResult;
using space::service::runProcess;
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

ProcessResult fail(const std::string& message) {
    ProcessResult result;
    result.exitCode = 1;
    result.err = message + "\n";
    return result;
}

ProcessResult succeed(const std::string& out = {}, const std::string& err = {}) {
    ProcessResult result;
    result.exitCode = 0;
    result.out = out;
    result.err = err;
    return result;
}

/// The network and the node's storage, shared by every peer.
struct FakeRadicle {
    fs::path storage;
    std::map<std::string, std::set<std::string>> delegates; // RID -> NIDs
    std::vector<std::string> patches;                        // the messages of opened patches
    std::vector<std::string> commands;                       // every rad command, for checking
    bool offline = false;
    int repositories = 0;

    fs::path repo(const std::string& rid) const { return storage / rid.substr(4); }
    fs::path copy(const std::string& rid, const std::string& nid) const {
        return repo(rid) / (nid.empty() ? std::string("canonical.git") : nid + ".git");
    }
    bool exists(const std::string& rid) const { return fs::exists(copy(rid, "") / "HEAD"); }
    static void initBare(const fs::path& path) {
        if (!fs::exists(path / "HEAD")) runProcess({"git", "init", "--quiet", "--bare", path.u8string()});
    }

    /// A peer's view: their node id, and whether they can run Radicle at all.
    RadiclePlaylistService::Tools toolsFor(const std::string& nid) {
        RadiclePlaylistService::Tools tools;
        tools.path = [](const fs::path& path) { return path.u8string(); };
        tools.webBase = "https://radicle.example";
        tools.run = [this, nid](const std::vector<std::string>& argv) {
            return argv.at(0) == "rad" ? rad(nid, argv) : git(nid, argv);
        };
        return tools;
    }

    ProcessResult rad(const std::string& nid, const std::vector<std::string>& argv) {
        std::string line;
        for (const auto& arg : argv) line += (line.empty() ? "" : " ") + arg;
        commands.push_back(line);
        const std::string command = argv.size() > 1 ? argv[1] : "";
        if (command == "self" && argv.size() > 2 && argv[2] == "--nid") return succeed(nid + "\n");
        if (command == "init") {
            const fs::path work = fs::u8path(argv.at(2));
            const std::string rid = "rad:zFakeRepositoryNumber" + std::string(1, static_cast<char>('A' + repositories++));
            initBare(copy(rid, ""));
            initBare(copy(rid, nid));
            for (const std::string& target : {copy(rid, "").u8string(), copy(rid, nid).u8string()}) {
                const auto pushed = runProcess({"git", "-C", work.u8string(), "push", "--quiet", target, "main:main"});
                if (!pushed.ok()) return fail("init failed: " + pushed.message());
            }
            delegates[rid].insert(nid);
            return succeed("Initializing public radicle repository\n", "Your Repository ID (RID) is " + rid + ".\n");
        }
        if (command == "inspect" && argv.size() > 3 && argv[3] == "--delegates") {
            if (!exists(argv[2])) return fail("repository " + argv[2] + " was not found");
            std::string out;
            for (const auto& delegate : delegates[argv[2]]) out += "did:key:" + delegate + " (peer)\n";
            return succeed(out);
        }
        if (command == "sync") return offline ? fail("no seeds found") : succeed("synced\n");
        if (command == "seed") return exists(argv.at(2)) ? succeed("seeding\n") : fail("not found on the network");
        return fail("unknown command " + line);
    }

    ProcessResult git(const std::string& nid, std::vector<std::string> argv) {
        // The rad:// URL among the arguments, as the remote helper would read it.
        size_t urlAt = argv.size();
        for (size_t i = 0; i < argv.size(); ++i)
            if (argv[i].rfind("rad://", 0) == 0) urlAt = i;
        if (urlAt == argv.size()) return runProcess(argv);
        const auto remote = GitRemote::parse(argv[urlAt]);
        if (!remote) return fail("bad rad URL " + argv[urlAt]);
        const std::string rid = "rad:" + remote->host;
        if (!exists(rid)) return fail("repository " + rid + " was not found in storage");
        const bool isPush = std::find(argv.begin(), argv.end(), "push") != argv.end();
        if (isPush && remote->path != nid) return fail("cannot push to a namespace that isn't yours");
        const fs::path target = copy(rid, remote->path);
        initBare(target); // a namespace with nothing yet
        argv[urlAt] = target.u8string();

        if (isPush && argv.back().find("refs/patches") != std::string::npos) {
            std::string message;
            for (size_t i = 0; i + 1 < argv.size(); ++i)
                if (argv[i] == "-o") message += (message.empty() ? "" : "|") + argv[i + 1];
            patches.push_back(message);
            return succeed({}, "To rad://" + remote->host + "\n * [new reference] HEAD -> refs/patches\n"
                               "Patch 5e2c9a1f0b7d4e3c8a6f2d1e0c9b8a7f6e5d4c3b opened\n");
        }
        auto result = runProcess(argv);
        // A delegate's push moves the canonical branch along (threshold 1).
        if (isPush && result.ok() && delegates[rid].count(nid)) {
            argv[urlAt] = copy(rid, "").u8string();
            runProcess(argv);
        }
        return result;
    }
};

std::unique_ptr<RadiclePlaylistService> peer(FakeRadicle& net, const fs::path& root, const std::string& device,
                                             const std::string& nid) {
    GitPlaylistService::Config config;
    config.cacheDir = root / ("cache-" + device);
    config.owner = [device] { return device; };
    return std::make_unique<RadiclePlaylistService>(config, net.toolsFor(nid));
}

const char* const kAliceNid = "z6MkAzicePeerAbcdefghijkmnpqrstuvwxyz";
const char* const kBobNid = "z6MkBobNodeAbcdefghijkmnopqrstuvwxyz12";

void testUrls() {
    const auto rid = GitRemote::parse("rad:z3gqcJUoA1n9HaHKufZs5FCSGazv5");
    check(rid && rid->isRadicle() && rid->host == "z3gqcJUoA1n9HaHKufZs5FCSGazv5" && rid->path.empty() &&
              rid->url == "rad://z3gqcJUoA1n9HaHKufZs5FCSGazv5",
          "a RID as rad prints it is the canonical repository, its case kept");
    const auto ns = GitRemote::parse("rad://z3gqcJUoA1n9HaHKufZs5FCSGazv5/z6MkPeer");
    check(ns && ns->isRadicle() && ns->path == "z6MkPeer" && ns->key() != rid->key(), "a peer's namespace");
    check(!GitRemote::parse("rad://notarid") && !GitRemote::parse("rad://z1/a/b"), "malformed rad URLs are refused");
    expect(findRadicleId("Your Repository ID (RID) is rad:z3gqcJUoA1n9HaHKufZs5FCSGazv5."),
           "rad:z3gqcJUoA1n9HaHKufZs5FCSGazv5", "the RID is found in rad's output");
    expect(findRadicleId("see rad:zshort and xrad:z3gqcJUoA1n9HaHKufZs5FCSGazv5"), "", "only whole, long RIDs");
}

void testProcess() {
    const auto version = runProcess({"git", "--version"});
    check(version.ok() && version.out.rfind("git version", 0) == 0, "a command's output is captured");
    const auto missing = runProcess({"bungalow-no-such-command"});
    check(!missing.ok() && missing.message().find("was not found") != std::string::npos,
          "a missing command says so: " + missing.message());
    const auto failing = runProcess({"git", "no-such-subcommand"});
    check(!failing.ok() && failing.exitCode > 0 && failing.message().find("no-such-subcommand") != std::string::npos,
          "a failing command reports its error output: " + failing.message());
}

void run(const fs::path& root) {
    FakeRadicle net;
    net.storage = root / "storage";
    fs::create_directories(net.storage);
    auto alice = peer(net, root, "alice", kAliceNid);
    auto laptop = peer(net, root, "alice-laptop", kAliceNid);
    auto bob = peer(net, root, "bob", kBobNid);

    GitPlaylistService::Config plain;
    plain.cacheDir = root / "cache-plain";
    GitPlaylistService generic(plain);

    // Publishing.
    std::string uri;
    expect(thrown([&] { uri = alice->createPlaylist("Road Trip"); }), "", "publishing a playlist");
    if (uri.empty()) return;
    const std::string url = GitPlaylistUri::remoteUrl(uri).value_or("");
    check(url.rfind("rad://zFakeRepositoryNumber", 0) == 0, "its URI names the canonical repository: " + url);
    check(alice->matchUri(uri) == 10 && generic.matchUri(uri) == 0, "Radicle takes rad:// URIs from plain git");
    check(alice->can(uri, PlaylistService::Write) && !alice->can(uri, PlaylistService::Fork),
          "the delegate may change it");
    expect(alice->nodeId(), kAliceNid, "the node id is learnt from rad self");
    check(alice->getPlaylist(uri) && alice->getPlaylist(uri)->name == "Road Trip", "it reads back");
    bool initRan = false;
    for (const auto& command : net.commands)
        if (command.find("rad init") == 0 && command.find("--name road-trip") != std::string::npos &&
            command.find("--default-branch main") != std::string::npos)
            initRan = true;
    check(initRan, "rad init publishes it under the repository name");

    alice->insertRefs(uri, 0, {"musik:isrc:A", "musik:isrc:B", "musik:isrc:C"});
    expect(thrown([&] { alice->sync(uri); }), "", "the change is sent to the delegate's namespace");

    // Subscribing.
    check(!bob->getPlaylist(uri), "a peer doesn't have it before syncing");
    check(bob->sync(uri), "syncing fetches it");
    expect(order(bob->getPlaylist(uri)), "musik:isrc:A,musik:isrc:B,musik:isrc:C", "the subscriber sees the playlist");
    check(!bob->can(uri, PlaylistService::Write) && bob->can(uri, PlaylistService::Fork),
          "a peer who isn't a delegate can fork it, not change it");

    // A second device of the delegate: learns it may write, then merges.
    check(laptop->sync(uri), "the laptop fetches it");
    check(laptop->can(uri, PlaylistService::Write), "rad inspect tells the laptop it is a delegate");
    alice->insertRefs(uri, 3, {"musik:isrc:D"});
    laptop->removeRows(uri, {0});
    expect(thrown([&] { alice->sync(uri); }), "", "one device sends");
    expect(thrown([&] { laptop->sync(uri); }), "", "the other merges and sends");
    expect(thrown([&] { alice->sync(uri); }), "", "and the first fetches the merge");
    expect(order(alice->getPlaylist(uri)), "musik:isrc:B,musik:isrc:C,musik:isrc:D", "both changes survive");
    expect(alice->getHead(uri), laptop->getHead(uri), "both devices agree");

    // Forking into bob's namespace and proposing the change.
    bob->sync(uri);
    std::string fork;
    expect(thrown([&] { fork = bob->forkPlaylist(uri); }), "", "forking");
    expect(GitPlaylistUri::remoteUrl(fork).value_or(""), url + "/" + kBobNid, "a fork is the peer's namespace");
    check(bob->can(fork, PlaylistService::Write), "the fork is the peer's to change");
    expect(bob->upstreamOf(fork), uri, "it knows the canonical playlist");
    bob->insertRefs(fork, 99, {"musik:isrc:Z"});
    std::string patch;
    expect(thrown([&] { patch = bob->requestMerge(fork, "One more", "Z belongs here"); }), "", "opening a patch");
    check(patch.rfind("https://radicle.example/rad:zFakeRepositoryNumber", 0) == 0 &&
              patch.find("/patches/5e2c9a1f0b7d4e3c8a6f2d1e0c9b8a7f6e5d4c3b") != std::string::npos,
          "the patch's web address: " + patch);
    check(net.patches.size() == 1 && net.patches[0] == "patch.message=One more|patch.message=Z belongs here",
          "the patch carries its title and description");

    // Anyone can open a peer's namespace.
    check(alice->sync(fork), "the delegate opens the peer's fork");
    expect(order(alice->getPlaylist(fork)), "musik:isrc:B,musik:isrc:C,musik:isrc:D,musik:isrc:Z", "and sees the change");
    check(!alice->can(fork, PlaylistService::Write), "but can't change it");
    check(!alice->can(uri, PlaylistService::Fork), "nor fork their own playlist");

    // Offline: the node's storage is still there.
    net.offline = true;
    alice->insertRefs(uri, 0, {"musik:isrc:O"});
    expect(thrown([&] { alice->sync(uri); }), "", "syncing offline works with the node's storage");
    net.offline = false;

    // Unknown repositories, and Radicle missing.
    const std::string unknown = GitPlaylistUri::make("rad://zUnknownRepositoryAbcdefghijk");
    check(!thrown([&] { bob->sync(unknown); }).empty(), "a repository nobody has can't be synced");
    GitPlaylistService::Config config;
    config.cacheDir = root / "cache-none";
    RadiclePlaylistService::Tools missing;
    missing.path = [](const fs::path& path) { return path.u8string(); };
    missing.run = [](const std::vector<std::string>& argv) {
        ProcessResult result;
        result.error = argv[0] + " was not found. Is it installed and on the PATH?";
        return result;
    };
    RadiclePlaylistService none(config, missing);
    const std::string error = thrown([&] { none.createPlaylist("X"); });
    check(error.find("Install Radicle") != std::string::npos, "without Radicle, creating says how to get it: " + error);
}

void removeAll(const fs::path& path) {
    std::error_code ec;
    for (const auto& entry : fs::recursive_directory_iterator(path, ec))
        fs::permissions(entry.path(), fs::perms::owner_write, fs::perm_options::add, ec);
    fs::remove_all(path, ec);
}

} // namespace

int main() {
    testUrls();
    if (!runProcess({"git", "--version"}).ok()) {
        std::cout << "git is not installed: the Radicle playlist tests that need it are skipped\n";
        return failures == 0 ? 0 : 1;
    }
    testProcess();
    const fs::path root = fs::temp_directory_path() /
                          ("bungalow-radicle-test-" +
                           std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    fs::create_directories(root);
    run(root);
    removeAll(root);
    if (failures == 0) std::cout << "All Radicle playlist tests passed\n";
    return failures == 0 ? 0 : 1;
}

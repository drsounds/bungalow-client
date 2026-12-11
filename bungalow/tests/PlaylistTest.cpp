// The playlist model: changes and how they apply, diffs, three-way merges,
// the row helpers, the JSON form, XSPF, git playlist URIs, and the policy
// that keeps playlists to references and metadata.

#include "playlist/MusikRef.h"
#include "playlist/Playlist.h"
#include "playlist/PlaylistPolicy.h"
#include "playlist/Upsl.h"
#include "playlist/Xspf.h"
#include "playlist/git/GitPlaylistUri.h"

#include <nlohmann/json.hpp>

#include <functional>
#include <iostream>
#include <string>
#include <vector>

using namespace space::playlist;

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

Playlist make(const std::string& uris, const std::string& name = "P") {
    Playlist p;
    p.name = name;
    size_t start = 0;
    while (start < uris.size()) {
        const size_t comma = uris.find(',', start);
        const std::string uri = uris.substr(start, comma == std::string::npos ? std::string::npos : comma - start);
        if (!uri.empty()) p.items.emplace_back(uri);
        if (comma == std::string::npos) break;
        start = comma + 1;
    }
    return p;
}

std::string order(const Playlist& p) {
    std::string out;
    for (const auto& item : p.items) out += (out.empty() ? "" : ",") + item.uri;
    return out;
}

void testApply() {
    Playlist p = make("a,b,c,d");
    check(applyChange(p, PlaylistChange::insert(1, {PlaylistItem("x"), PlaylistItem("y")})), "insert applies");
    expect(order(p), "a,x,y,b,c,d", "insert");
    check(applyChange(p, PlaylistChange::remove(1, 2)), "remove applies");
    expect(order(p), "a,b,c,d", "remove");
    check(applyChange(p, PlaylistChange::move(0, 2, 2)), "move applies");
    expect(order(p), "c,d,a,b", "move a block down");
    check(applyChange(p, PlaylistChange::move(3, 1, 0)), "move up applies");
    expect(order(p), "b,c,d,a", "move one up");
    check(applyChange(p, PlaylistChange::rename("New")) && p.name == "New", "rename");
    check(applyChange(p, PlaylistChange::describe("Words")) && p.description == "Words", "describe");

    check(!applyChange(p, PlaylistChange::insert(9, {PlaylistItem("z")})), "insert past the end is refused");
    check(!applyChange(p, PlaylistChange::remove(3, 2)), "remove past the end is refused");
    check(!applyChange(p, PlaylistChange::move(0, 1, 4)), "move past the end is refused");
    Playlist q = make("a,b");
    check(!applyChanges(q, {PlaylistChange::remove(0, 1), PlaylistChange::remove(5, 1)}) && order(q) == "a,b",
          "a list of changes applies whole or not at all");
}

void testRows() {
    Playlist p = make("a,b,c,d,e,f");
    const auto removals = removeRows({4, 1, 2, 9, 2}, 6);
    check(removals.size() == 2, "one removal per run");
    check(applyChanges(p, removals), "row removals apply");
    expect(order(p), "a,d,f", "rows removed");

    for (const auto& [rows, position, expected, newRows] :
         std::vector<std::tuple<std::vector<int>, int, std::string, std::vector<int>>>{
             {{4}, 0, "e,a,b,c,d,f", {0}},
             {{0}, 6, "b,c,d,e,f,a", {5}},
             {{1, 3}, 5, "a,c,e,b,d,f", {3, 4}},
             {{3, 1}, 0, "b,d,a,c,e,f", {0, 1}},
             {{0, 5}, 3, "b,c,a,f,d,e", {2, 3}},
             {{2}, 2, "a,b,c,d,e,f", {2}},
         }) {
        Playlist m = make("a,b,c,d,e,f");
        std::vector<int> got;
        const auto changes = moveRows(rows, position, 6, &got);
        check(applyChanges(m, changes), "row moves apply");
        expect(order(m), expected, "moveRows to " + std::to_string(position));
        check(got == newRows, "moveRows reports where the rows went (to " + std::to_string(position) + ")");
    }
}

void testDiffAndMerge() {
    const Playlist from = make("a,b,c,d,e", "Old");
    Playlist to = make("a,x,c,e,y", "New");
    to.description = "D";
    const auto changes = diff(from, to);
    Playlist replayed = from;
    check(applyChanges(replayed, changes), "the diff applies to what it was made from");
    expect(order(replayed), order(to), "the diff turns one into the other");
    check(replayed.name == "New" && replayed.description == "D", "the diff renames and describes");
    check(diff(to, to).empty(), "no diff between equals");

    // The diff names what it removes, so its removals are self-checking...
    for (const auto& change : changes)
        if (change.kind == PlaylistChange::Kind::Remove)
            check(static_cast<int>(change.items.size()) == change.count, "a diff's removal names its items");
    PlaylistChange removeB = PlaylistChange::remove(1);
    removeB.items = {PlaylistItem("b")};
    Playlist shifted = make("x,a,b,c");
    check(!applyChange(shifted, removeB), "a removal that names its items fits only where they are");
    // ...and can be replayed without the playlist they were made on.
    check(replayChange(shifted, removeB, shifted), "replaying it finds them");
    expect(order(shifted), "x,a,c", "the named item is the one removed");
    PlaylistChange moveC = PlaylistChange::move(2, 1, 0);
    moveC.items = {PlaylistItem("c")};
    Playlist again = make("c,a,b");
    check(replayChange(again, moveC, again) && order(again) == "c,a,b", "a move finds its item where it is now");
    expect(describe(changes), "Rename to \"New\", change the description, add 2 items, remove 2 items",
           "changes described");

    // Both sides changed the same playlist.
    const Playlist base = make("a,b,c,d");
    const Playlist ours = make("a,b,x,c");      // inserted x after b, removed d
    const Playlist theirs = make("z,a,c,d");    // inserted z at the top, removed b
    const Playlist merged = merge(base, ours, theirs);
    expect(order(merged), "z,a,x,c", "a merge keeps both sides' changes");

    // The same insertion on both sides is kept once.
    expect(order(merge(make("a,b"), make("a,n,b"), make("a,n,b"))), "a,n,b", "the same insertion once");
    // Moving an item the other side moved too, or removed.
    expect(order(merge(make("a,b,c"), make("c,a,b"), make("a,b"))), "a,b", "moving a removed item does nothing");
    expect(order(merge(make("a,b,c"), make("b,c"), make("c,b,a"))), "c,b", "removing a moved item finds it");
}

void testJson() {
    Playlist p = make("musik:isrc:A,musik:upc:B", "Name");
    p.items[0].title = "Song";
    p.items[0].durationMs = 1234;
    p.description = "desc";
    p.owner = "@me@x.y";
    const Playlist back = playlistFromJson(toJson(p));
    check(back.items == p.items && back.name == p.name && back.description == p.description && back.owner == p.owner,
          "a playlist survives JSON");

    PlaylistRevision r;
    r.id = "abc";
    r.parents = {"p1"};
    r.author = "me";
    r.timestamp = 42;
    r.message = "m";
    r.changes = {PlaylistChange::rename("N"), PlaylistChange::insert(0, {PlaylistItem("u")}),
                 PlaylistChange::remove(1, 2), PlaylistChange::move(0, 1, 3), PlaylistChange::describe("d")};
    r.changes[2].items = {PlaylistItem("x"), PlaylistItem("y")}; // a removal that names its items
    const auto rs = revisionsFromJson(toJson(std::vector<PlaylistRevision>{r}));
    check(rs.size() == 1 && rs[0].changes == r.changes && rs[0].parents == r.parents && rs[0].timestamp == 42,
          "revisions survive JSON");

    const auto parsed = changesFromJson(nlohmann::json::parse(
        R"([{"op":"insert","position":0,"items":["musik:isrc:X",{"uri":"musik:isrc:Y","title":"T"}]},
            {"op":"remove","position":1}])"));
    check(parsed.size() == 2 && parsed[0].items.size() == 2 && parsed[0].items[1].title == "T" &&
              parsed[1].count == 1,
          "changes from JSON, with items as URIs and a default count");
    bool threw = false;
    try {
        changeFromJson(nlohmann::json::parse(R"({"op":"explode"})"));
    } catch (const std::invalid_argument&) {
        threw = true;
    }
    check(threw, "an unknown change is refused");
}

void testXspf() {
    Playlist p = make("musik:isrc:GBAYE0601498,musik:artist:A%20%26%20B:release:R:name:S", "Rock & <Roll>");
    p.owner = "@me@example.social";
    p.description = "Line \"one\"";
    p.items[0].title = "Song";
    p.items[0].creator = "Band";
    p.items[0].durationMs = 180000;
    const std::string xml = xspf::write(p);
    check(xml.find("<location>musik:isrc:GBAYE0601498</location>") != std::string::npos, "location holds the URI");
    check(xml.find("Rock &amp; &lt;Roll&gt;") != std::string::npos, "text is escaped");
    std::string error;
    const auto back = xspf::read(xml, &error);
    check(back.has_value(), "XSPF reads back: " + error);
    if (back) {
        check(back->items == p.items, "the items survive XSPF");
        check(back->name == p.name && back->owner == p.owner && back->description == p.description,
              "name, owner and description survive XSPF");
    }
    const auto empty = xspf::read(xspf::write(make("", "Empty")));
    check(empty && empty->items.empty() && empty->name == "Empty", "an empty playlist");
    check(!xspf::read("<html/>").has_value(), "not a playlist");
    check(!xspf::read("<playlist>").has_value(), "broken XML");
    const auto foreign = xspf::read(
        "<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\"><trackList>"
        "<track><location> http://example.com/a </location><extension application=\"x\"><title>no</title>"
        "</extension></track><track><title>no location</title></track></trackList></playlist>");
    check(foreign && foreign->items.size() == 1 && foreign->items[0].uri == "http://example.com/a" &&
              foreign->items[0].title.empty(),
          "a foreign XSPF: trimmed locations, extensions and location-less tracks ignored");
}

// The policy: what a change may put in a playlist, and what is kept of a
// playlist read from elsewhere or written out.
std::string thrown(const std::function<void()>& f) {
    try {
        f();
    } catch (const std::exception& e) {
        return e.what();
    }
    return {};
}

void testPolicy() {
    const PlaylistItem good("musik:isrc:GBAYE0601498");
    check(policy::checkItem(good).empty(), "a musik: reference is a shareable entry");
    check(thrown([&] { policy::checkChanges({PlaylistChange::insert(0, {good})}); }).empty(),
          "inserting references is allowed");

    const std::string magnet = thrown([] {
        policy::checkChanges({PlaylistChange::insert(0, {PlaylistItem("magnet:?xt=urn:btih:abc")})});
    });
    check(magnet.find("BitTorrent") != std::string::npos, "a magnet link is refused: " + magnet);
    check(!thrown([] { policy::checkChanges({PlaylistChange::insert(0, {PlaylistItem("file:///C:/a.mp3")})}); })
               .empty(),
          "a local file is refused");
    check(!thrown([] {
              policy::checkChanges({PlaylistChange::insert(0, {PlaylistItem("https://x.example/a.flac")})});
          }).empty(),
          "a direct link to an audio file is refused");
    PlaylistItem smuggled("musik:isrc:A");
    smuggled.title = std::string(600, 'A');  // a file, base64 encoded, in the title
    check(!thrown([&] { policy::checkChanges({PlaylistChange::insert(0, {smuggled})}); }).empty(),
          "encoded data in a title is refused");
    check(!thrown([] { policy::checkChanges({PlaylistChange::rename(std::string(300, 'n') + " x")}); }).empty(),
          "an over-long name is refused");
    check(!thrown([] { policy::checkChanges({PlaylistChange::describe("ed2k://|file|a.zip|1|abc|/")}); }).empty(),
          "a peer-to-peer link in the description is refused");
    check(!thrown([] { policy::checkChanges({}, "see magnet:?xt=urn:btih:abc"); }).empty(),
          "a peer-to-peer link in the change's message is refused");
    check(!thrown([] {
              policy::checkChanges({PlaylistChange::insert(
                  0, std::vector<PlaylistItem>(policy::kMaxItems + 1, PlaylistItem("musik:isrc:A")))});
          }).empty(),
          "too many entries are refused");
    check(thrown([] { policy::checkChanges({PlaylistChange::remove(0, 1), PlaylistChange::move(0, 1, 2)}); })
              .empty(),
          "removing and moving entries is allowed");

    // Someone else's repository.
    const auto read = xspf::read(
        "<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\"><title>Mix</title><trackList>"
        "<track><location>musik:isrc:A</location><title>Kept</title></track>"
        "<track><location>magnet:?xt=urn:btih:abc</location></track>"
        "<track><location>https://t.example/album.torrent</location></track>"
        "<track><location>file:///home/x/a.mp3</location></track>"
        "<track><location>data:audio/mpeg;base64,SUQz</location></track>"
        "<track><location>musik:isrc:B</location><title>" + std::string(400, 'Q') + "</title></track>"
        "</trackList></playlist>");
    check(read && read->items.size() == 2 && read->items[0].uri == "musik:isrc:A" &&
              read->items[0].title == "Kept" && read->items[1].uri == "musik:isrc:B" && read->items[1].title.empty(),
          "reading XSPF keeps references and metadata only");

    // Writing out.
    Playlist mixed = make("musik:isrc:A,file:///C:/Music/a.mp3,musik:isrc:B", "Mine");
    const std::string xml = xspf::write(mixed);
    check(xml.find("file:") == std::string::npos && xml.find("musik:isrc:B") != std::string::npos,
          "writing XSPF leaves local files out");

    // A link carrying a playlist.
    Upsl link;
    link.handle = "@me@localhost";
    link.playlistId = "7b0e1c4e-0000-4000-8000-000000000000";
    link.name = "Shared";
    link.refs = {"musik:isrc:A", "C:\\Music\\a.mp3", "magnet:?xt=urn:btih:abc", "musik:isrc:B"};
    const auto parsed = Upsl::parse(link.embeddedUri());
    check(parsed && parsed->refs == std::vector<std::string>({"musik:isrc:A", "musik:isrc:B"}),
          "a shared link carries only shareable references");
}

// musik: links for a local file's details (RFC-0002).
void testMusikRefs() {
    MusicMetadata m;
    m.isrc = "gb-aye-06-01498";
    m.title = "Ignored";
    expect(musikRef(m), "musik:isrc:GBAYE0601498", "a valid ISRC wins, normalized");

    m = {};
    m.isrc = "local:2f6c";  // the library's own key, not an ISRC
    m.title = "Karma Police";
    m.version = "Live";
    m.artist = "Radiohead";
    m.release = "OK Computer";
    m.trackNumber = 6;
    expect(musikRef(m), "musik:artist:Radiohead:release:OK%20Computer:track:6:name:Karma%20Police:version:Live",
           "the name form with artist and album");

    m.trackNumber = 0;
    m.version.clear();
    m.artist = "AC/DC: Live";
    expect(musikRef(m), "musik:artist:AC%2FDC%3A%20Live:release:OK%20Computer:name:Karma%20Police",
           "delimiters in names are encoded, no track without a number");

    m.artist.clear();
    m.albumArtist = "Various Artists";
    expect(musikRef(m), "musik:artist:Various%20Artists:release:OK%20Computer:name:Karma%20Police",
           "the album artist when there is no artist");

    m = {};
    m.title = "Xtal";
    m.artist = "Aphex Twin";
    expect(musikRef(m), "musik:track?name=Xtal&artist_name=Aphex%20Twin", "the query form without an album");
    m.artist.clear();
    m.release = "SAW 85-92";
    m.trackNumber = 1;
    expect(musikRef(m), "musik:track?name=Xtal&release_name=SAW%2085-92&number=1",
           "the query form without an artist");

    m = {};
    expect(musikRef(m), "", "nothing to name it by");
    m.title = "  ";
    expect(musikRef(m), "", "a blank title");

    check(isValidIsrc("USRC17607839") && !isValidIsrc("USRC1760783") && !isValidIsrc("U1RC17607839") &&
              !isValidIsrc("LOCAL:ABCDEF"),
          "ISRC validation");
    expect(musikReleaseRef("Aphex Twin", "Drukqs"), "musik:artist:Aphex%20Twin:release:Drukqs", "a release");
    expect(musikReleaseRef("", "Drukqs"), "", "a release needs an artist");
    expect(musikArtistRef("Sigur R\xc3\xb3s"), "musik:artist:Sigur%20R%C3%B3s", "an artist, UTF-8 encoded");

    // What they become is shareable.
    for (const auto& ref : {"musik:artist:Radiohead:release:OK%20Computer:track:6:name:Karma%20Police",
                            "musik:track?name=Xtal&artist_name=Aphex%20Twin"})
        check(policy::checkItem(PlaylistItem(ref)).empty(), std::string(ref) + " can be in a playlist");
}

void testGitUris() {
    const auto https = GitRemote::parse("https://GitHub.com/Alice/Summer-Mix.git");
    check(https && https->scheme == "https" && https->host == "github.com" && https->owner() == "Alice" &&
              https->name() == "Summer-Mix",
          "an HTTPS URL");
    const auto scp = GitRemote::parse("git@github.com:alice/mix.git");
    check(scp && scp->scpLike && scp->isSsh() && scp->user == "git" && scp->host == "github.com" &&
              scp->owner() == "alice" && scp->name() == "mix",
          "an scp-like SSH URL");
    const auto ssh = GitRemote::parse("ssh://git@example.org:2222/~bob/lists/mix.git");
    check(ssh && ssh->port == "2222" && ssh->name() == "mix", "an ssh:// URL with a port");
    const auto drive = GitRemote::parse("C:\\Playlists\\mix.git");
    check(drive && drive->isLocal() && drive->name() == "mix", "a Windows path is local, not scp-like");

    // Navigation spells musik: as bungalow: and friends; the URI survives it.
    const std::string aliasUri = GitPlaylistUri::make("git@github.com:alice/mix.git");
    const std::string aliased = "bungalow:" + aliasUri.substr(std::string("musik:").size());
    check(GitPlaylistUri::remoteUrl(aliased).value_or("") == "git@github.com:alice/mix.git",
          "a git playlist URI is read under the bungalow: alias");
    expect(GitPlaylistUri::canonicalUri(aliased), aliasUri, "and spelled back as musik:");
    expect(GitPlaylistUri::canonicalUri("bungalow:playlist:other:x"), "bungalow:playlist:other:x",
           "other URIs are left alone");
    check(!GitPlaylistUri::isGitPlaylistUri("bungalow:playlist:gitx:abc"), "only the exact prefix counts");
    const auto file = GitRemote::parse("file:///C:/Playlists/mix.git");
    check(file && file->isLocal() && file->path == "C:/Playlists/mix.git", "a file URL");
    check(!GitRemote::parse("ftp://example.org/x").has_value(), "other schemes are refused");
    const auto secret = GitRemote::parse("https://user:pass@example.org/a/b.git");
    check(secret && secret->user == "user", "a password in a URL is not kept");

    expect(GitRemote::parse("https://github.com/alice/a.git")->key(),
           GitRemote::parse("https://GITHUB.com/alice/a")->key(), "keys ignore case of the host and .git");

    expect(joinGitBase("git@github.com:alice", "mix"), "git@github.com:alice/mix.git", "base: scp-like");
    expect(joinGitBase("https://gitlab.com/alice/", "mix"), "https://gitlab.com/alice/mix.git", "base: trailing /");
    expect(joinGitBase("D:\\Playlists", "mix"), "D:\\Playlists\\mix.git", "base: a folder");
    expect(joinGitBase("git@example.org:", "mix"), "git@example.org:mix.git", "base: host only");
    expect(scp->sibling("other"), "git@github.com:alice/other.git", "sibling");
    expect(gitRepositoryName("Sommar: 2026, mix!"), "sommar-2026-mix", "repository name");
    expect(gitRepositoryName("åäö"), "playlist", "a name with nothing usable");

    const std::string uri = GitPlaylistUri::make("git@github.com:alice/mix.git");
    check(uri.rfind("musik:playlist:git:", 0) == 0, "git playlist URI prefix");
    expect(GitPlaylistUri::remoteUrl(uri).value_or("?"), "git@github.com:alice/mix.git", "the URI decodes");
    check(!GitPlaylistUri::isGitPlaylistUri("musik:playlist:git:!!!"), "a bad body is refused");
    check(!GitPlaylistUri::isGitPlaylistUri("musik:isrc:X"), "other URIs are not git playlists");
}

} // namespace

int main() {
    testApply();
    testRows();
    testDiffAndMerge();
    testJson();
    testXspf();
    testGitUris();
    testPolicy();
    testMusikRefs();
    if (failures == 0) std::cout << "All playlist tests passed\n";
    return failures == 0 ? 0 : 1;
}

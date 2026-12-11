// Tests for the content policy: peer-to-peer file-sharing links are refused
// coming in, and only references and metadata go out.

#include "SPContentPolicy.h"
#include "SPDataTransfer.h"

#include <cstdlib>
#include <iostream>
#include <string>

using namespace space;

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) {
        std::cerr << "FAILED: " << what << "\n";
        ++failures;
    }
}

void blocked(const std::string& text, const std::string& network) {
    const std::string found = policy::findPeerToPeerLink(text);
    check(found == network, "\"" + text + "\" links to " + network + " (found \"" + found + "\")");
    check(!policy::checkIncoming(text), "\"" + text + "\" is refused coming in");
    check(!policy::checkShareableUri(text), "\"" + text + "\" is refused going out");
}

void allowedIn(const std::string& text) {
    check(policy::findPeerToPeerLink(text).empty(), "\"" + text + "\" is no peer-to-peer link");
    check(policy::checkIncoming(text).allowed(), "\"" + text + "\" may come in");
}

void shareable(const std::string& uri) {
    const auto verdict = policy::checkShareableUri(uri);
    check(verdict.allowed(), "\"" + uri + "\" may be shared (" + verdict.reason + ")");
}

void notShareable(const std::string& uri) {
    check(!policy::checkShareableUri(uri), "\"" + uri + "\" may not be shared");
}

void testPeerToPeer() {
    blocked("magnet:?xt=urn:btih:c12fe1c06bba254a9dc9f519b335aa7c1367a88a&dn=album", "BitTorrent");
    blocked("MAGNET:?XT=URN:BTIH:C12FE1C06BBA254A9DC9F519B335AA7C1367A88A", "BitTorrent");
    blocked("magnet:?xt=urn:btmh:1220caf1e1c30e81cb361b9ee167c4aa64228a7fa4fa9f6105232b28ad099f3a302e", "BitTorrent");
    blocked("https://tracker.example/download/album.torrent", "BitTorrent");
    blocked("https://tracker.example/get?file=album.torrent&x=1", "BitTorrent");
    blocked("C:\\Users\\me\\Downloads\\Album [FLAC].torrent", "BitTorrent");
    blocked("https://example.com/r?to=magnet%3A%3Fxt%3Durn%3Abtih%3Aabc", "BitTorrent");
    blocked("https://example.com/r?to=magnet%253A%253Fxt%253Durn%253Abtih%253Aabc", "BitTorrent");  // twice encoded
    blocked("data:application/x-bittorrent;base64,ZDg6YW5ub3VuY2U=", "BitTorrent");
    blocked("bungalow:search:magnet:?xt=urn:btih:abc", "BitTorrent");
    blocked("ed2k://|file|Album.zip|123456|0123456789ABCDEF0123456789ABCDEF|/", "eDonkey");
    blocked("dchub://hub.example:411", "Direct Connect");
    blocked("adc://hub.example:1511", "Direct Connect");
    blocked("adcs://hub.example:1511", "Direct Connect");
    blocked("gnutella:host:1.2.3.4:6346", "Gnutella");
    blocked("thunder://QUFodHRwOi8vZXhhbXBsZS5jb20vYS56aXBaWg==", "Thunder");
    blocked("flashget://W2h0dHA6Ly9leGFtcGxlLmNvbS9hLnppcF0=&abc", "FlashGet");
    blocked("qqdl://aHR0cDovL2V4YW1wbGUuY29tL2EuemlwCg==", "QQ Download");
    blocked("sig2dat:///|File:%20a.mp3|Length:1|UUHash:=abc=|", "Kazaa");
    blocked("https://indexer.example/getnzb/album.nzb", "Usenet NZB");
    // In the middle of pasted text, too.
    blocked("Here you go: magnet:?xt=urn:btih:abc enjoy", "BitTorrent");
}

void testNotPeerToPeer() {
    allowedIn("musik:isrc:USRC17607839");
    allowedIn("https://www.youtube.com/watch?v=dQw4w9WgXcQ");
    allowedIn("bungalow:search:magnetic fields");
    allowedIn("bungalow:search:magnet: the album");      // a word, not a link
    allowedIn("bungalow:search:torrent of love");
    allowedIn("https://example.com/the.torrents/list");  // not a .torrent file
    allowedIn("rad:z3gqcJUoA1n9HaHKufZs5FCSGazv5");        // Radicle is how playlists are shared
    allowedIn("musik:federated:user:@me@localhost:playlist:7b0e:adc:gnet:uris:ed2k");  // base62 tokens
    allowedIn("bungalow:artist:Thunder");
}

void testShareable() {
    shareable("musik:isrc:USRC17607839");
    shareable("musik:federated:user:@me@localhost:playlist:7b0e1c4e-0000-4000-8000-000000000000");
    shareable("bungalow:artist:abc");
    shareable("spotify:track:4uLU6hMCjMI75M1A2tKUQC");
    shareable("https://www.youtube.com/watch?v=dQw4w9WgXcQ");
    shareable("https://musicbrainz.org/recording/0a1b");

    notShareable("");
    notShareable("file:///C:/Music/song.mp3");
    notShareable("file:///home/me/Music/song.flac");
    notShareable("C:\\Music\\song.mp3");
    notShareable("C:/Music/song.mp3");
    notShareable("/home/me/Music/song.flac");
    notShareable("\\\\server\\share\\song.mp3");
    notShareable("~/Music/song.mp3");
    notShareable("song.mp3");                              // not a URI
    notShareable("data:audio/mpeg;base64,SUQzBAAAAAAA");    // the file itself
    notShareable("blob:https://example.com/1234");
    notShareable("ftp://files.example/album.zip");
    notShareable("sftp://files.example/song");
    notShareable("smb://nas/music/song.mp3");
    notShareable("https://example.com/music/song.mp3");
    notShareable("https://example.com/music/Song%20One.FLAC?dl=1");
    notShareable("https://example.com/album.zip#x");
    notShareable("https://mega.nz/file/abc#key");
    notShareable("https://www.mediafire.com/file/abc/album");
    notShareable("https://cdn.rapidgator.net/file/abc");
    notShareable("musik:isrc:A\nB");                       // control characters
    notShareable("musik:x:" + std::string(policy::kMaxUriLength, 'a'));
}

void testMetadata() {
    check(policy::checkMetadata("Bohemian Rhapsody", 100, "A title").allowed(), "a title is metadata");
    check(policy::checkMetadata("Line one\nline two\ttabbed", 100, "Notes").allowed(), "line breaks and tabs");
    check(policy::checkMetadata("", 100, "A title").allowed(), "empty text");
    check(!policy::checkMetadata(std::string(101, 'x') + " y", 100, "A title"), "too long");
    check(!policy::checkMetadata("a\x01" "b", 100, "A title"), "control characters");
    const std::string base64(400, 'Q');
    check(!policy::checkMetadata("cover " + base64, 4096, "The description"), "a run of encoded data");
    check(!policy::checkMetadata("get it at magnet:?xt=urn:btih:abc", 4096, "The description"),
          "a peer-to-peer link in the text");
    const auto verdict = policy::checkMetadata(std::string(101, 'x') + " y", 100, "A title");
    check(verdict.reason.rfind("A title", 0) == 0, "the reason names the field");
}

void testIncomingTransfer() {
    std::string reported;
    policy::setReporter([&](const std::string& message) { reported = message; });

    const auto clean = SPDataTransfer::fromText("musik:isrc:A\nhttps://youtu.be/x");
    check(clean.uris.size() == 2, "clean text passes");
    check(reported.empty(), "nothing reported for clean text");

    const auto mixed = SPDataTransfer::fromText("musik:isrc:A\r\nmagnet:?xt=urn:btih:abc\r\nhttps://youtu.be/x\n"
                                                "https://t.example/a.torrent");
    check(mixed.uris.size() == 2 && mixed.uris[0] == "musik:isrc:A" && mixed.uris[1] == "https://youtu.be/x",
          "peer-to-peer links are dropped from pasted text");
    check(reported.find("BitTorrent") != std::string::npos, "the drop is reported: " + reported);

    policy::setReporter(nullptr);
    policy::report("no one listens");  // must not crash
}

} // namespace

int main() {
    testPeerToPeer();
    testNotPeerToPeer();
    testShareable();
    testMetadata();
    testIncomingTransfer();
    if (failures == 0) std::cout << "All content policy tests passed\n";
    return failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}

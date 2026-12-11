#ifndef SP_CONTENT_POLICY_H
#define SP_CONTENT_POLICY_H

#include <cstddef>
#include <functional>
#include <string>
#include <vector>

/// What Bungalow lets in and what it lets out.
///
/// In: links to peer-to-peer file-sharing networks known for piracy
/// (BitTorrent magnet links and .torrent files, eDonkey, Direct Connect,
/// Gnutella, the Thunder/FlashGet/QQ download links, Kazaa, Usenet NZB
/// files) are refused wherever they enter: pasting, the address and search
/// fields, links and navigation.
///
/// Out: what Bungalow shares (playlists, in git repositories, on Radicle, in
/// links) holds only references and metadata. A shareable reference is a URI
/// that names a work, not a copy of one: no local files or paths, no content
/// embedded in the URI (data:), no file-transfer protocols, no direct links
/// to audio, video or archive files, no file-hosting services. Metadata is
/// short plain text, so a file can't ride along encoded in a title.
namespace space {
namespace policy {

/// Why something was refused, as a sentence for the user; empty when allowed.
struct Verdict {
    std::string reason;
    bool allowed() const { return reason.empty(); }
    explicit operator bool() const { return allowed(); }
};

/// The peer-to-peer file-sharing network `text` links to anywhere in it,
/// e.g. "BitTorrent" or "eDonkey"; empty when none. Percent-encoded links
/// count too.
std::string findPeerToPeerLink(const std::string& text);

/// For anything coming in (pasted text, a typed or followed link): refuses
/// peer-to-peer file-sharing links.
Verdict checkIncoming(const std::string& text);

/// For a URI that is going to be shared, e.g. as a playlist entry: besides
/// checkIncoming(), refuses anything that is or carries a file rather than
/// naming a work.
Verdict checkShareableUri(const std::string& uri);

/// For shared text (a name, title, description): at most `maxLength` bytes,
/// no control characters but tabs and line breaks, no long runs of encoded
/// data and no peer-to-peer links. `what` names the field in the reason.
Verdict checkMetadata(const std::string& text, size_t maxLength, const std::string& what);

/// Longest URI checkShareableUri() accepts.
constexpr size_t kMaxUriLength = 4096;

/// `uris` without the ones checkIncoming() refuses; says so through report()
/// when it drops any.
std::vector<std::string> filterIncoming(const std::vector<std::string>& uris);

/// Where refusals the user should hear about go; the app shows them in its
/// info bar. Without a reporter they are dropped.
void setReporter(std::function<void(const std::string& message)> reporter);
void report(const std::string& message);

} // namespace policy
} // namespace space

#endif // SP_CONTENT_POLICY_H

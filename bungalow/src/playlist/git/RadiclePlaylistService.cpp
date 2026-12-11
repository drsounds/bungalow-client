#ifdef BUNGALOW_GIT

#include "playlist/git/RadiclePlaylistService.h"

#include "playlist/git/GitPlaylistUri.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <random>
#include <stdexcept>

namespace space {
namespace playlist {

namespace fs = std::filesystem;

namespace {

bool isBase58(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) && c != '0' && c != 'O' && c != 'I' && c != 'l';
}

std::string trim(const std::string& s) {
    const size_t begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    return s.substr(begin, s.find_last_not_of(" \t\r\n") - begin + 1);
}

std::string ridOf(const GitRemote& remote) { return "rad:" + remote.host; }

/// The URL of the user's namespace in the repository: where they push.
std::string ownCopy(const GitRemote& remote, const std::string& nid) {
    return "rad://" + remote.host + "/" + nid;
}

/// What to tell the user when Radicle refused, with what usually fixes it.
std::string explain(const std::string& what, const service::ProcessResult& result) {
    std::string message = what + ": " + result.message();
    std::string lower = message;
    for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    if (lower.find("passphrase") != std::string::npos || lower.find("agent") != std::string::npos ||
        lower.find("signer") != std::string::npos || lower.find("key") != std::string::npos)
        message += "\nUnlock your Radicle key with `rad auth`, or set RAD_PASSPHRASE.";
    else if (lower.find("node") != std::string::npos && lower.find("running") != std::string::npos)
        message += "\nStart your Radicle node with `rad node start`.";
    return message;
}

std::string randomSuffix() {
    std::random_device device;
    std::uniform_int_distribution<unsigned> digit(0, 15);
    std::string out;
    for (int i = 0; i < 12; ++i) out += "0123456789abcdef"[digit(device)];
    return out;
}

/// The patch id `git push … refs/patches` reports ("Patch 2f1a… opened").
std::string findPatchId(const std::string& text) {
    for (size_t at = text.find("atch "); at != std::string::npos; at = text.find("atch ", at + 1)) {
        size_t i = at + 5;
        size_t end = i;
        while (end < text.size() && std::isxdigit(static_cast<unsigned char>(text[end]))) ++end;
        if (end - i >= 7) return text.substr(i, end - i);
    }
    return {};
}

#ifndef _WIN32
// Radicle installs its tools in ~/.radicle/bin, which a desktop session's
// PATH may lack; a shell puts it first. "$0" "$@" keep the arguments as they are.
const char* const kWithRadiclePath = "export PATH=\"$HOME/.radicle/bin:$PATH\"; exec \"$0\" \"$@\"";
#endif

} // namespace

std::string findRadicleId(const std::string& text) {
    for (size_t at = text.find("rad:z"); at != std::string::npos; at = text.find("rad:z", at + 1)) {
        if (at > 0 && (std::isalnum(static_cast<unsigned char>(text[at - 1])) || text[at - 1] == '/')) continue;
        size_t end = at + 4;
        while (end < text.size() && isBase58(text[end])) ++end;
        if (end - at >= 4 + 20) return text.substr(at, end - at);
    }
    return {};
}

// ── Tools ───────────────────────────────────────────────────────────────────

RadiclePlaylistService::Tools RadiclePlaylistService::localTools() {
    Tools tools;
#ifdef _WIN32
    tools.run = [](const std::vector<std::string>& argv) { return service::runProcess(argv); };
#else
    tools.run = [](const std::vector<std::string>& argv) {
        std::vector<std::string> line = {"/bin/sh", "-c", kWithRadiclePath};
        line.insert(line.end(), argv.begin(), argv.end());
        return service::runProcess(line);
    };
#endif
    tools.path = [](const fs::path& path) { return path.u8string(); };
    return tools;
}

RadiclePlaylistService::Tools RadiclePlaylistService::wslTools(const std::string& distro) {
    Tools tools;
    tools.run = [distro](const std::vector<std::string>& argv) {
        std::vector<std::string> line = {"wsl.exe"};
        if (!distro.empty()) {
            line.push_back("-d");
            line.push_back(distro);
        }
        // A login shell for the user's environment (the agent holding their
        // key), with Radicle's own folder on the PATH.
        for (const char* part : {"--exec", "sh", "-lc", "export PATH=\"$HOME/.radicle/bin:$PATH\"; exec \"$0\" \"$@\""})
            line.push_back(part);
        line.insert(line.end(), argv.begin(), argv.end());
        return service::runProcess(line);
    };
    tools.path = [](const fs::path& path) {
        std::string text = path.u8string();
        for (auto& c : text)
            if (c == '\\') c = '/';
        // C:/x -> /mnt/c/x, as WSL mounts the drives; //wsl$/Distro/x -> /x.
        if (text.size() >= 2 && std::isalpha(static_cast<unsigned char>(text[0])) && text[1] == ':')
            return "/mnt/" + std::string(1, static_cast<char>(std::tolower(static_cast<unsigned char>(text[0])))) +
                   text.substr(2);
        for (const char* share : {"//wsl$/", "//wsl.localhost/"}) {
            const size_t length = std::strlen(share);
            if (text.compare(0, length, share) == 0) {
                const size_t slash = text.find('/', length);
                return slash == std::string::npos ? std::string("/") : text.substr(slash);
            }
        }
        return text;
    };
    return tools;
}

// ── The service ─────────────────────────────────────────────────────────────

RadiclePlaylistService::RadiclePlaylistService(Config config, Tools tools)
    : GitPlaylistService(std::move(config)), m_tools(std::move(tools)) {}

service::ProcessResult RadiclePlaylistService::rad(const std::vector<std::string>& args) const {
    std::vector<std::string> argv = {"rad"};
    argv.insert(argv.end(), args.begin(), args.end());
    return m_tools.run(argv);
}

service::ProcessResult RadiclePlaylistService::git(const fs::path& clone, const std::vector<std::string>& args) const {
    // The clone is bare and named explicitly (git may refuse to find a bare
    // repository by itself, safe.bareRepository), and belongs to this app's
    // user, who may not be the tools' (WSL).
    std::vector<std::string> argv = {"git", "-c", "safe.directory=*", "--git-dir=" + m_tools.path(clone)};
    argv.insert(argv.end(), args.begin(), args.end());
    return m_tools.run(argv);
}

std::string RadiclePlaylistService::nodeId() const {
    std::lock_guard<std::mutex> lock(m_nodeMutex);
    return m_nodeId;
}

std::string RadiclePlaylistService::requireNodeId() const {
    if (std::string known = nodeId(); !known.empty()) return known;
    const auto result = rad({"self", "--nid"});
    const std::string nid = trim(result.out);
    if (!result.ok() || nid.size() < 2 || nid[0] != 'z' || !std::all_of(nid.begin(), nid.end(), isBase58))
        throw std::runtime_error(
            result.ok() ? "Radicle has no identity yet. Create one with `rad auth`."
                        : explain("Radicle could not be run", result) +
                              "\nInstall Radicle from https://radicle.xyz and create your identity with `rad auth`.");
    std::lock_guard<std::mutex> lock(m_nodeMutex);
    m_nodeId = nid;
    return nid;
}

std::optional<bool> RadiclePlaylistService::isDelegate(const std::string& rid) const {
    const std::string nid = requireNodeId();
    const auto result = rad({"inspect", rid, "--delegates"});
    if (!result.ok()) return std::nullopt;
    return result.out.find(nid) != std::string::npos;
}

int RadiclePlaylistService::matchRemote(const GitRemote& remote) const {
    return remote.isRadicle() ? 10 : 0;
}

bool RadiclePlaylistService::ownsRemote(const GitRemote& remote) const {
    // The user's own namespace. Whether they are a delegate of the canonical
    // playlist is learnt on fetch and kept with the clone (isOwn()).
    const std::string nid = nodeId();
    return remote.isRadicle() && !nid.empty() && remote.path == nid;
}

service::PlaylistService::Features RadiclePlaylistService::getFeatures() const {
    return CreatesPlaylists | Versioned | Forks | MergeRequests;
}

service::PlaylistService::Permissions RadiclePlaylistService::getPermissions(const std::string& uri) const {
    const auto remote = remoteOf(uri);
    if (!remote) return None;
    // Deleting forgets the copy here; the network keeps the repository.
    Permissions permissions = Read | Share | Delete;
    permissions |= isOwn(*remote) ? Write : Fork;
    return permissions;
}

std::string RadiclePlaylistService::createPlaylist(const std::string& name) {
    requireNodeId(); // says what is missing before anything is made

    Playlist playlist;
    playlist.name = name;
    playlist.owner = config().owner ? config().owner() : std::string();
    const fs::path work = config().cacheDir / ("new-" + randomSuffix());
    struct Cleanup {
        fs::path dir;
        ~Cleanup() {
            try {
                RadiclePlaylistService::removeFolder(dir);
            } catch (const std::exception&) {
            }
        }
    } cleanup{work};
    writeStarterRepository(work, playlist, "Create playlist \"" + name + "\"");

    // Publishing makes the repository's identity, with the user as its delegate.
    const auto init = rad({"init", m_tools.path(work), "--name", gitRepositoryName(name), "--description", name,
                           "--default-branch", "main", "--public", "--no-confirm"});
    if (!init.ok()) throw std::runtime_error(explain("Radicle could not publish the playlist", init));
    std::string rid = findRadicleId(init.out + "\n" + init.err);
    if (rid.empty()) {
        const auto inspect = rad({"inspect", m_tools.path(work)});
        rid = findRadicleId(inspect.out);
    }
    if (rid.empty()) throw std::runtime_error("Radicle published the playlist but didn't say its id: " + init.message());

    const std::string url = "rad://" + rid.substr(4);
    const auto remote = GitRemote::parse(url);
    if (!remote) throw std::runtime_error("Radicle gave an id that isn't one: " + rid);
    prepareClone(*remote, true, "main");
    const std::string uri = GitPlaylistUri::make(remote->url);
    sync(uri); // takes the first commit from the node's storage
    return uri;
}

void RadiclePlaylistService::fetch(const fs::path& clone, const GitRemote& remote) const {
    const std::string rid = ridOf(remote);
    const std::vector<std::string> fetchArgs = {"fetch", "--no-tags", remote.url,
                                                "+refs/heads/*:refs/remotes/origin/*"};
    // The network first, into the node's storage. Offline is normal on a
    // peer-to-peer network: what the storage has is used then.
    const auto synced = rad({"sync", rid, "--fetch"});
    auto fetched = git(clone, fetchArgs);
    if (!fetched.ok()) {
        // Not kept by the node yet: seeding it fetches it from the peers that have it.
        const auto seeded = rad({"seed", rid});
        fetched = git(clone, fetchArgs);
        if (!fetched.ok()) {
            std::string message = explain("Radicle has no copy of " + rid, fetched);
            if (!seeded.ok()) message += "\n" + seeded.message();
            else if (!synced.ok()) message += "\n" + synced.message();
            throw std::runtime_error(message);
        }
    }
    // Whether the user may change the canonical playlist: are they a delegate?
    if (remote.path.empty())
        if (const auto delegate = isDelegate(rid)) setOwn(remote, *delegate);
}

void RadiclePlaylistService::push(const fs::path& clone, const GitRemote& remote, const std::string& branch) const {
    // Peers only ever write to their own namespace; for a delegate, Radicle
    // moves the canonical branch along with it.
    const std::string target = ownCopy(remote, requireNodeId());
    const std::string spec = "refs/heads/" + branch + ":refs/heads/" + branch;
    const auto pushed = git(clone, {"push", target, spec});
    if (!pushed.ok()) throw std::runtime_error(explain("Radicle refused the playlist's changes", pushed));
    rad({"sync", ridOf(remote), "--announce"}); // tell the peers; they fetch when they can
}

void RadiclePlaylistService::createRemoteRepository(const GitRemote&, const std::string&) {
    // A namespace is made by the first push to it.
}

std::string RadiclePlaylistService::forkRemoteRepository(const GitRemote& source) {
    // A fork is the user's namespace in the same repository.
    return ownCopy(source, requireNodeId());
}

std::string RadiclePlaylistService::openMergeRequest(const GitRemote& fork, const GitRemote& upstream,
                                                     const std::string& branch, const std::string&,
                                                     const std::string& title, const std::string& body) {
    if (fork.host != upstream.host)
        throw std::runtime_error("A patch can only be opened in the repository the fork is part of.");
    std::vector<std::string> args = {"push", "-o", "patch.message=" + (title.empty() ? "Playlist changes" : title)};
    if (!body.empty()) {
        args.push_back("-o");
        args.push_back("patch.message=" + body);
    }
    args.push_back(ownCopy(fork, requireNodeId()));
    args.push_back("refs/heads/" + branch + ":refs/patches");
    const auto opened = git(clonePath(fork), args);
    if (!opened.ok()) throw std::runtime_error(explain("Radicle could not open the patch", opened));
    rad({"sync", ridOf(fork), "--announce"});
    const std::string patch = findPatchId(opened.err + "\n" + opened.out);
    std::string url = m_tools.webBase + "/" + ridOf(fork) + "/patches";
    if (!patch.empty()) url += "/" + patch;
    return url;
}

} // namespace playlist
} // namespace space

#endif // BUNGALOW_GIT

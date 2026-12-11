#pragma once

#include "playlist/git/GitPlaylistService.h"
#include "service/Process.h"

#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <vector>

namespace space {
namespace playlist {

/// Git playlists on Radicle (https://radicle.xyz), the peer-to-peer network
/// for git repositories: no host at all, just the user's Radicle node and
/// the peers that seed their playlists.
///
/// A Radicle repository is named by its repository id (RID, rad:z…) and is
/// reached as the git remote rad://<RID>, through Radicle's git remote
/// helper. So a Radicle playlist is a git playlist (RFC-0003) whose URL is
/// rad://<RID>: musik:playlist:git:<base62 of rad://<RID>>. Every peer that
/// keeps a copy of a repository has a namespace in it, rad://<RID>/<NID>:
///
///  - the canonical playlist, rad://<RID>, is what the repository's
///    delegates agree on; the user can change it when they are a delegate,
///    as for the playlists they create here (`rad init`);
///  - a fork is the user's own namespace in the same repository,
///    rad://<RID>/<their NID>; anyone else's namespace can be opened too;
///  - proposing a fork's changes opens a Radicle patch.
///
/// Radicle signs everything with the user's key, so commits are sent with
/// Radicle's own tools rather than libgit2: `git` (with git-remote-rad) moves
/// commits between the service's clone and the node's storage, and `rad`
/// syncs the storage with the network. Reading, changing, history and
/// merging work on the clone, as for any git playlist. The user's key must
/// be usable without a prompt: unlocked with `rad auth` (ssh-agent), or
/// RAD_PASSPHRASE set.
///
/// The network is peer to peer, so being offline is normal: a sync that
/// can't reach other peers still works with the node's storage.
class RadiclePlaylistService final : public GitPlaylistService {
public:
    /// How Radicle's tools are run.
    struct Tools {
        /// Runs `argv`, whose argv[0] is "rad" or "git". Blocks.
        std::function<service::ProcessResult(const std::vector<std::string>& argv)> run;
        /// A local path as the tools see it.
        std::function<std::string(const std::filesystem::path& path)> path;
        /// Where patches can be followed on the web: <webBase>/rad:<RID>/patches/<id>.
        std::string webBase = "https://app.radicle.xyz/nodes/seed.radicle.garden";
    };

    /// The tools on this computer's PATH (and ~/.radicle/bin).
    static Tools localTools();
    /// The tools in a WSL distribution ("" for the default one), for Windows,
    /// where Radicle runs under WSL. Paths are passed as /mnt/<drive>/….
    static Tools wslTools(const std::string& distro);

    RadiclePlaylistService(Config config, Tools tools);

    static constexpr const char* kId = "bungalow.radicle.playlists";

    std::string getId() const override { return kId; }
    std::string getName() const override { return "Radicle playlists"; }

    /// The user's identity is their Radicle key; there is no sign-in here.
    bool supportsLogin() const override { return false; }

    /// Creating and forking need no playlist host: Radicle is the host.
    Features getFeatures() const override;
    Permissions getPermissions(const std::string& uri) const override;
    /// Publishes a new repository on Radicle (`rad init`), with the user as
    /// its delegate. Background thread: it runs Radicle's tools.
    std::string createPlaylist(const std::string& name) override;

    /// The user's node id (NID, z6Mk…), "" when it isn't known yet.
    std::string nodeId() const;

protected:
    int matchRemote(const GitRemote& remote) const override;
    bool ownsRemote(const GitRemote& remote) const override;
    void fetch(const std::filesystem::path& clone, const GitRemote& remote) const override;
    void push(const std::filesystem::path& clone, const GitRemote& remote, const std::string& branch) const override;
    void createRemoteRepository(const GitRemote& remote, const std::string& description) override;
    std::string forkRemoteRepository(const GitRemote& source) override;
    bool supportsMergeRequests() const override { return true; }
    std::string openMergeRequest(const GitRemote& fork, const GitRemote& upstream, const std::string& branch,
                                 const std::string& upstreamBranch, const std::string& title,
                                 const std::string& body) override;

private:
    /// The user's NID, asking `rad self` the first time. Throws when Radicle
    /// can't be run or has no identity yet.
    std::string requireNodeId() const;
    service::ProcessResult rad(const std::vector<std::string>& args) const;
    service::ProcessResult git(const std::filesystem::path& clone, const std::vector<std::string>& args) const;
    /// Whether the user is one of the repository's delegates; nullopt when Radicle can't say.
    std::optional<bool> isDelegate(const std::string& rid) const;

    Tools m_tools;
    mutable std::mutex m_nodeMutex;
    mutable std::string m_nodeId;
};

/// The repository id, rad:z…, in `text` (as `rad` prints it); "" when there is none.
std::string findRadicleId(const std::string& text);

} // namespace playlist
} // namespace space

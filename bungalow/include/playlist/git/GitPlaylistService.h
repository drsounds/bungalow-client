#pragma once

#include "playlist/git/GitPlaylistUri.h"
#include "service/BackgroundWorker.h"
#include "service/PlaylistService.h"

#include <filesystem>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace space {
namespace playlist {

/// Playlists hosted in git repositories, one playlist per repository: the
/// playlist is playlist.xspf at the root (see xspf), and every change to it
/// is a commit. Any git host will do, over HTTPS or SSH, or a folder (a
/// network drive, say), which makes it a decentralized way to share
/// playlists:
///
///  - The user chooses where their playlists are hosted, the base ("git@github.com:alice",
///    "https://git.example.org/alice", "D:\Playlists"). A new playlist is a new
///    repository there, <base>/<name>.git, and is pushed when it changes.
///  - Anyone's playlist is opened, or subscribed to by adding it to the
///    rootlist, by its URI: musik:playlist:git:<base62 of the repository URL>
///    (GitPlaylistUri). Opening it pulls its new commits.
///  - A playlist that isn't the user's can be forked into a repository of
///    their own, changed there, and proposed back (a pull request) where the
///    host has them.
///
/// The service keeps a bare clone of each repository it has opened in its
/// cache folder; reads and changes work on it, and sync() exchanges commits
/// with the repository. Changes made on both sides are merged by replaying
/// the user's changes onto theirs (playlist::merge()), so there are no
/// conflicts to resolve by hand.
///
/// Credentials: SSH uses the user's agent, then the keys in their .ssh
/// folder, and checks the host against known_hosts. HTTPS uses the
/// credentials the user signs in with, per host (this Service's sign-in);
/// public repositories need none to be read.
///
/// A hosting service's own features (creating repositories, forks, pull
/// requests through its API) come from a subclass per host, which claims
/// that host's URLs by ranking higher in matchRemote(), as
/// GitHubPlaylistService does for github.com.
class GitPlaylistService : public virtual service::PlaylistService {
public:
    /// One field the user is asked to fill in.
    struct Field {
        std::string label;
        std::string value;   ///< initial in, entered out
        std::string hint;
        bool        required = true;
    };

    struct Config {
        /// Where the clones are kept, one folder per repository.
        std::filesystem::path cacheDir;
        /// Where the user's own playlists are hosted: the base new repositories
        /// are made under. "" when the user hasn't chosen one.
        std::function<std::string()> base;
        /// The user's SSH folder (~/.ssh); empty to use only the agent.
        std::filesystem::path sshDir;
        /// Who a new playlist belongs to (its XSPF <creator>), e.g. the
        /// user's federated handle. Optional.
        std::function<std::string()> owner;
        /// Asks the user to fill in `fields`; false when they cancel. UI thread.
        std::function<bool(const std::string& title, std::vector<Field>& fields)> ask;
        /// Keeps a secret (credentials) between runs, under `key`; an empty
        /// value forgets it. Optional: without them sign-ins last one run.
        std::function<std::string(const std::string& key)> loadSecret;
        std::function<void(const std::string& key, const std::string& value)> saveSecret;
        /// Where sign-ins are checked (on the network) and where they report.
        service::Executor background;
        service::Executor ui;
    };

    explicit GitPlaylistService(Config config);
    ~GitPlaylistService() override;

    static constexpr const char* kId = "bungalow.git.playlists";
    static constexpr const char* kPlaylistFile = "playlist.xspf";

    std::string getId() const override { return kId; }
    std::string getName() const override { return "Git playlists"; }
    std::string getIconPath() const override { return "icons/MusicNote.svg"; }

    // AuthAspect: HTTPS credentials for hosts that have no service of their own.
    bool supportsLogin() const override { return true; }
    void login(std::function<void(const SPSession& session)> onSuccess,
               std::function<void(const std::string& error)> onError) override;
    void logout() override;
    bool isLoggedIn() const override;
    SPSession getSession() const override;

    // PlaylistService
    int matchUri(const std::string& uri) const override;
    Features getFeatures() const override;
    std::vector<Playlist> getPlaylists() override;
    std::optional<Playlist> getPlaylist(const std::string& uri) override;
    Permissions getPermissions(const std::string& uri) const override;
    std::string createPlaylist(const std::string& name) override;
    /// Forgets the clone. The repository itself is left as it is.
    void deletePlaylist(const std::string& uri) override;
    std::string applyChanges(const std::string& uri, const std::vector<PlaylistChange>& changes,
                             const std::string& message) override;
    std::string getHead(const std::string& uri) override;
    std::vector<PlaylistRevision> getRevisions(const std::string& uri, const std::string& since = "",
                                               int limit = 50) override;
    std::optional<Playlist> getSnapshot(const std::string& uri, const std::string& revision) override;
    std::string receiveRevisions(const std::string& uri, const std::vector<PlaylistRevision>& revisions) override;
    /// Clones the repository the first time, then fetches, merges and, when
    /// the user may write, pushes.
    bool sync(const std::string& uri) override;
    std::string forkPlaylist(const std::string& uri) override;
    std::string requestMerge(const std::string& uri, const std::string& title, const std::string& body) override;

    /// The folder the clone of the repository is kept in.
    std::filesystem::path clonePath(const GitRemote& remote) const;
    /// The playlist `uri` was forked from, "" when it isn't a fork.
    std::string upstreamOf(const std::string& uri) const;

protected:
    struct Credentials {
        std::string user;
        std::string password;
    };

    /// How well this service suits the repository: 0 not at all, 1 for any
    /// repository libgit2 can reach (this one), more for a service for that host.
    virtual int matchRemote(const GitRemote& remote) const;
    /// Whether the repository is the user's to write to: under their base,
    /// or created or forked here.
    virtual bool ownsRemote(const GitRemote& remote) const;
    /// The HTTPS credentials to use for the repository; false for none.
    virtual bool credentialsFor(const GitRemote& remote, Credentials& out) const;
    /// Makes the repository a new playlist is pushed to, where the host
    /// doesn't make it on the first push. This one makes a bare repository
    /// for a folder and leaves hosts to make it on push, as GitLab and Gitea
    /// can. Background thread; throws when it can't.
    virtual void createRemoteRepository(const GitRemote& remote, const std::string& description);
    /// The URL of a new repository of the user's to fork `source` into, made
    /// on the host when that is how the host forks. This one names one next
    /// to the base (and throws without one) and leaves making it to
    /// createRemoteRepository().
    virtual std::string forkRemoteRepository(const GitRemote& source);
    /// Whether the host takes merge (pull) requests through openMergeRequest().
    virtual bool supportsMergeRequests() const { return false; }
    /// Proposes `branch` of `fork` to `upstreamBranch` of `upstream`. Returns
    /// a URL to follow it at. Background thread.
    virtual std::string openMergeRequest(const GitRemote& fork, const GitRemote& upstream, const std::string& branch,
                                         const std::string& upstreamBranch, const std::string& title,
                                         const std::string& body);

    /// Fetches the repository's branches into the clone as refs/remotes/origin/*.
    /// A branch the repository doesn't have yet is simply missing; throws
    /// when the repository can't be reached. Called without the clone lock.
    virtual void fetch(const std::filesystem::path& clone, const GitRemote& remote) const;
    /// Sends `branch` of the clone to the repository. Throws when it is
    /// refused, e.g. because someone else's commits got there first.
    virtual void push(const std::filesystem::path& clone, const GitRemote& remote, const std::string& branch) const;

    /// Makes the clone of `remote` when there is none, with whether it is the
    /// user's and the branch the playlist is on ("" to settle it on fetch).
    void prepareClone(const GitRemote& remote, bool own, const std::string& branch);
    /// Records whether the playlist in the clone of `remote` is the user's to change.
    void setOwn(const GitRemote& remote, bool own) const;
    /// Makes a repository with a working copy at `dir` whose one commit, on
    /// main, holds `playlist`: what tools that publish a repository start from.
    static void writeStarterRepository(const std::filesystem::path& dir, const Playlist& playlist,
                                       const std::string& message);
    /// Removes a folder, including the read-only files git keeps objects in.
    static void removeFolder(const std::filesystem::path& dir);

    /// The repository of `uri` when this service handles it.
    std::optional<GitRemote> remoteOf(const std::string& uri) const;
    /// Whether the user may change the playlist: ownsRemote(), or recorded so in its clone.
    bool isOwn(const GitRemote& remote) const;

    const Config& config() const { return m_config; }
    std::string base() const { return m_config.base ? m_config.base() : std::string(); }
    /// Runs `task` on the UI executor (at once without one).
    void onUi(std::function<void()> task) const;
    void onBackground(std::function<void()> task) const;

private:
    struct CredentialContext;
    friend struct CredentialContext;

    void loadCredentials();
    void saveCredentials() const;

    Config m_config;
    mutable std::mutex m_mutex;          // the clones
    mutable std::mutex m_credentialsMutex;
    std::map<std::string, Credentials> m_credentials; // by host
};

} // namespace playlist
} // namespace space

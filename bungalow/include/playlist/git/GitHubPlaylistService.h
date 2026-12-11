#pragma once

#include "playlist/git/GitPlaylistService.h"

#include <mutex>
#include <string>

namespace space {
namespace playlist {

/// Git playlists on GitHub: the github.com repositories, which it claims
/// from GitPlaylistService by ranking higher in matchRemote(). On top of
/// plain git it uses GitHub's REST API, signed in with a personal access
/// token (with access to the user's repositories):
///
///  - a new playlist's repository is created under the user (or an
///    organisation) before it is first pushed;
///  - forks are GitHub forks, so they can be proposed back;
///  - the changes of a fork are proposed as a pull request.
///
/// The token is also what HTTPS pushes sign in with; SSH URLs
/// (git@github.com:…) use the user's SSH keys as for any host.
class GitHubPlaylistService final : public GitPlaylistService {
public:
    /// `apiBase` is where the API is, for tests; GitHub's by default.
    explicit GitHubPlaylistService(Config config, std::string apiBase = "https://api.github.com");

    static constexpr const char* kId = "bungalow.github.playlists";

    std::string getId() const override { return kId; }
    std::string getName() const override { return "GitHub playlists"; }

    void login(std::function<void(const SPSession& session)> onSuccess,
               std::function<void(const std::string& error)> onError) override;
    void logout() override;
    bool isLoggedIn() const override;
    SPSession getSession() const override;

    /// The signed-in user's GitHub login, "" when signed out.
    std::string userName() const;

protected:
    int matchRemote(const GitRemote& remote) const override;
    bool ownsRemote(const GitRemote& remote) const override;
    bool credentialsFor(const GitRemote& remote, Credentials& out) const override;
    void createRemoteRepository(const GitRemote& remote, const std::string& description) override;
    std::string forkRemoteRepository(const GitRemote& source) override;
    bool supportsMergeRequests() const override { return true; }
    std::string openMergeRequest(const GitRemote& fork, const GitRemote& upstream, const std::string& branch,
                                 const std::string& upstreamBranch, const std::string& title,
                                 const std::string& body) override;

private:
    std::string token() const;
    void save() const;

    std::string        m_apiBase;
    mutable std::mutex m_accountMutex;
    std::string        m_token;
    std::string        m_login;
};

} // namespace playlist
} // namespace space

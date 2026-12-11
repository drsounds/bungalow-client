#include "playlist/git/GitHubPlaylistService.h"

#ifdef BUNGALOW_GIT

#include "service/HttpClient.h"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <stdexcept>

namespace space {
namespace playlist {
namespace {

constexpr const char* kUserAgent = "Bungalow";
constexpr const char* kAccept = "application/vnd.github+json";

std::string lower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string trim(const std::string& s) {
    const size_t begin = s.find_first_not_of(" \t\r\n");
    if (begin == std::string::npos) return {};
    return s.substr(begin, s.find_last_not_of(" \t\r\n") - begin + 1);
}

std::vector<std::string> headers(const std::string& token) {
    std::vector<std::string> out = {"X-GitHub-Api-Version: 2022-11-28"};
    if (!token.empty()) out.push_back("Authorization: Bearer " + token);
    return out;
}

// GitHub's reason for a failed call, from its JSON error body.
std::string reason(const service::HttpResponse& response) {
    if (response.status == 0) return response.error.empty() ? "GitHub could not be reached" : response.error;
    const auto json = nlohmann::json::parse(response.body, nullptr, false);
    std::string message = json.is_object() ? json.value("message", "") : "";
    if (json.is_object() && json.contains("errors") && json["errors"].is_array())
        for (const auto& error : json["errors"])
            if (error.is_object() && error.contains("message") && error["message"].is_string())
                message += (message.empty() ? "" : ": ") + error["message"].get<std::string>();
    return "GitHub answered " + std::to_string(response.status) + (message.empty() ? "" : " (" + message + ")");
}

nlohmann::json requireJson(const service::HttpResponse& response, std::initializer_list<int> ok) {
    if (std::find(ok.begin(), ok.end(), response.status) == ok.end()) throw std::runtime_error(reason(response));
    auto json = nlohmann::json::parse(response.body, nullptr, false);
    if (json.is_discarded()) throw std::runtime_error("GitHub's answer could not be read");
    return json;
}

} // namespace

GitHubPlaylistService::GitHubPlaylistService(Config config, std::string apiBase)
    : GitPlaylistService(std::move(config)), m_apiBase(std::move(apiBase)) {
    if (!this->config().loadSecret) return;
    const auto json = nlohmann::json::parse(this->config().loadSecret("github"), nullptr, false);
    if (json.is_object()) {
        m_token = json.value("token", "");
        m_login = json.value("login", "");
    }
}

int GitHubPlaylistService::matchRemote(const GitRemote& remote) const {
    return remote.host == "github.com" || remote.host == "www.github.com" ? 10 : 0;
}

std::string GitHubPlaylistService::token() const {
    std::lock_guard<std::mutex> lock(m_accountMutex);
    return m_token;
}

std::string GitHubPlaylistService::userName() const {
    std::lock_guard<std::mutex> lock(m_accountMutex);
    return m_login;
}

void GitHubPlaylistService::save() const {
    if (!config().saveSecret) return;
    std::lock_guard<std::mutex> lock(m_accountMutex);
    config().saveSecret("github", m_token.empty() ? std::string()
                                                  : nlohmann::json{{"token", m_token}, {"login", m_login}}.dump());
}

void GitHubPlaylistService::login(std::function<void(const SPSession&)> onSuccess,
                                  std::function<void(const std::string&)> onError) {
    std::vector<Field> fields = {
        {"Personal access token", "",
         "A GitHub token that may read and write your repositories (fine-grained: Contents, Administration "
         "and Pull requests; classic: repo)"},
    };
    if (!config().ask || !config().ask("Sign in to GitHub", fields)) {
        onUi([onError] { if (onError) onError("Signing in was cancelled."); });
        return;
    }
    const std::string candidate = trim(fields[0].value);
    if (candidate.empty()) {
        onUi([onError] { if (onError) onError("Enter a personal access token."); });
        return;
    }
    // Who the token belongs to, asked off the UI thread.
    onBackground([this, candidate, onSuccess, onError] {
        std::string error;
        std::string name;
        try {
            const auto user = requireJson(
                service::httpGet(m_apiBase + "/user", kUserAgent, kAccept, 15, headers(candidate)), {200});
            name = user.value("login", "");
            if (name.empty()) error = "GitHub didn't say who the token belongs to.";
        } catch (const std::exception& e) {
            error = e.what();
        }
        onUi([this, candidate, name, error, onSuccess, onError] {
            if (!error.empty()) {
                if (onError) onError(error);
                return;
            }
            {
                std::lock_guard<std::mutex> lock(m_accountMutex);
                m_token = candidate;
                m_login = name;
            }
            save();
            if (onSuccess) onSuccess(getSession());
        });
    });
}

void GitHubPlaylistService::logout() {
    {
        std::lock_guard<std::mutex> lock(m_accountMutex);
        m_token.clear();
        m_login.clear();
    }
    save();
}

bool GitHubPlaylistService::isLoggedIn() const {
    return !token().empty();
}

SPSession GitHubPlaylistService::getSession() const {
    const std::string name = userName();
    if (token().empty() || name.empty()) return {};
    SPUser user;
    user.id = name;
    user.name = name;
    return SPSession(user, getId());
}

bool GitHubPlaylistService::ownsRemote(const GitRemote& remote) const {
    if (GitPlaylistService::ownsRemote(remote)) return true;
    const std::string name = userName();
    return !name.empty() && lower(remote.owner()) == lower(name);
}

bool GitHubPlaylistService::credentialsFor(const GitRemote&, Credentials& out) const {
    const std::string current = token();
    if (current.empty()) return false;
    out = {"x-access-token", current};
    return true;
}

void GitHubPlaylistService::createRemoteRepository(const GitRemote& remote, const std::string& description) {
    const std::string current = token();
    if (current.empty())
        throw std::runtime_error("Sign in to GitHub (under Accounts) so the playlist's repository can be made.");
    const std::string owner = remote.owner();
    const bool mine = lower(owner) == lower(userName());
    const std::string url = mine ? m_apiBase + "/user/repos" : m_apiBase + "/orgs/" + owner + "/repos";
    const nlohmann::json body = {{"name", remote.name()},
                                 {"description", description.empty() ? "A Bungalow playlist" : description},
                                 {"private", false},
                                 {"auto_init", false}};
    const auto response =
        service::httpPost(url, body.dump(), "application/json", kUserAgent, kAccept, 30, headers(current));
    // 422: it exists already, which is as good.
    if (response.status == 201 || response.status == 422) return;
    throw std::runtime_error("The repository " + remote.url + " could not be made: " + reason(response));
}

std::string GitHubPlaylistService::forkRemoteRepository(const GitRemote& source) {
    const std::string current = token();
    if (current.empty()) throw std::runtime_error("Sign in to GitHub (under Accounts) to fork playlists.");
    const auto fork = requireJson(service::httpPost(m_apiBase + "/repos/" + source.owner() + "/" + source.name() +
                                                        "/forks",
                                                    "{}", "application/json", kUserAgent, kAccept, 60,
                                                    headers(current)),
                                  {200, 201, 202});
    // In the form the user's own repositories are in.
    const auto userBase = GitRemote::parse(joinGitBase(base(), "x"));
    const bool ssh = userBase ? userBase->isSsh() : source.isSsh();
    const std::string url = fork.value(ssh ? "ssh_url" : "clone_url", "");
    if (url.empty()) throw std::runtime_error("GitHub didn't say where the fork is.");
    return url;
}

std::string GitHubPlaylistService::openMergeRequest(const GitRemote& fork, const GitRemote& upstream,
                                                    const std::string& branch, const std::string& upstreamBranch,
                                                    const std::string& title, const std::string& body) {
    const std::string current = token();
    if (current.empty()) throw std::runtime_error("Sign in to GitHub (under Accounts) to open pull requests.");
    const nlohmann::json request = {{"title", title.empty() ? "Changes to the playlist" : title},
                                    {"body", body},
                                    {"head", fork.owner() + ":" + branch},
                                    {"base", upstreamBranch}};
    const auto pull = requireJson(service::httpPost(m_apiBase + "/repos/" + upstream.owner() + "/" +
                                                        upstream.name() + "/pulls",
                                                    request.dump(), "application/json", kUserAgent, kAccept, 30,
                                                    headers(current)),
                                  {201});
    return pull.value("html_url", "");
}

} // namespace playlist
} // namespace space

#endif // BUNGALOW_GIT

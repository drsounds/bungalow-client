#include "playlist/git/GitPlaylistService.h"

#ifdef BUNGALOW_GIT

#include "playlist/PlaylistPolicy.h"
#include "playlist/Xspf.h"

#include <ctime>
#include <git2.h>
#include <git2/sys/errors.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <memory>
#include <stdexcept>

namespace space {
namespace playlist {

namespace fs = std::filesystem;

namespace {

// ── libgit2 plumbing ────────────────────────────────────────────────────────

template <class T, void (*Free)(T*)> struct Deleter {
    void operator()(T* p) const { if (p) Free(p); }
};
template <class T, void (*Free)(T*)> using GitPtr = std::unique_ptr<T, Deleter<T, Free>>;

using RepoPtr = GitPtr<git_repository, git_repository_free>;
using RemotePtr = GitPtr<git_remote, git_remote_free>;
using CommitPtr = GitPtr<git_commit, git_commit_free>;
using TreePtr = GitPtr<git_tree, git_tree_free>;
using BlobPtr = GitPtr<git_blob, git_blob_free>;
using BuilderPtr = GitPtr<git_treebuilder, git_treebuilder_free>;
using SignaturePtr = GitPtr<git_signature, git_signature_free>;
using ConfigPtr = GitPtr<git_config, git_config_free>;
using WalkPtr = GitPtr<git_revwalk, git_revwalk_free>;
using RefPtr = GitPtr<git_reference, git_reference_free>;
using ObjectPtr = GitPtr<git_object, git_object_free>;
using RefIterPtr = GitPtr<git_reference_iterator, git_reference_iterator_free>;

std::string lastError(const std::string& fallback) {
    const git_error* error = git_error_last();
    return error && error->message && *error->message ? std::string(error->message) : fallback;
}

// Throws the error libgit2 reports when `result` is one.
void check(int result, const std::string& what) {
    if (result < 0) throw std::runtime_error(what + ": " + lastError("unknown error"));
}

std::string hex(const git_oid& oid) {
    char buffer[GIT_OID_MAX_HEXSIZE + 1] = {};
    git_oid_tostr(buffer, sizeof buffer, &oid);
    return buffer;
}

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

RepoPtr openClone(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path / "HEAD", ec)) return nullptr;
    git_repository* repo = nullptr;
    if (git_repository_open_bare(&repo, path.u8string().c_str()) < 0) return nullptr;
    return RepoPtr(repo);
}

RepoPtr requireClone(const fs::path& path) {
    RepoPtr repo = openClone(path);
    if (!repo) throw std::runtime_error("This playlist hasn't been fetched yet.");
    return repo;
}

ConfigPtr configOf(git_repository* repo) {
    git_config* config = nullptr;
    check(git_repository_config(&config, repo), "Reading the repository's settings");
    return ConfigPtr(config);
}

std::string configString(git_repository* repo, const char* name) {
    ConfigPtr config = configOf(repo);
    git_buf buf = GIT_BUF_INIT;
    std::string value;
    if (git_config_get_string_buf(&buf, config.get(), name) == 0) value.assign(buf.ptr, buf.size);
    git_buf_dispose(&buf);
    return value;
}

bool configBool(git_repository* repo, const char* name) {
    ConfigPtr config = configOf(repo);
    int value = 0;
    return git_config_get_bool(&value, config.get(), name) == 0 && value;
}

void setConfig(git_repository* repo, const char* name, const std::string& value) {
    ConfigPtr config = configOf(repo);
    check(git_config_set_string(config.get(), name, value.c_str()), "Saving the repository's settings");
}

void setConfig(git_repository* repo, const char* name, bool value) {
    ConfigPtr config = configOf(repo);
    check(git_config_set_bool(config.get(), name, value ? 1 : 0), "Saving the repository's settings");
}

std::string originUrl(git_repository* repo) {
    git_remote* remote = nullptr;
    if (git_remote_lookup(&remote, repo, "origin") < 0) return {};
    RemotePtr owned(remote);
    const char* url = git_remote_url(remote);
    return url ? url : "";
}

// The branch the playlist is on: "main" for the ones made here, the
// repository's default for the others (chosen once it is fetched).
std::string branchOf(git_repository* repo) {
    const std::string configured = configString(repo, "bungalow.branch");
    if (!configured.empty()) return configured;
    git_reference* head = nullptr;
    if (git_reference_lookup(&head, repo, "HEAD") == 0) {
        RefPtr owned(head);
        if (git_reference_type(head) == GIT_REFERENCE_SYMBOLIC) {
            const std::string target = git_reference_symbolic_target(head);
            const std::string prefix = "refs/heads/";
            if (target.rfind(prefix, 0) == 0) return target.substr(prefix.size());
        }
    }
    return "main";
}

std::optional<git_oid> refTarget(git_repository* repo, const std::string& name) {
    git_oid oid;
    if (git_reference_name_to_id(&oid, repo, name.c_str()) < 0) return std::nullopt;
    return oid;
}

std::optional<git_oid> localTip(git_repository* repo, const std::string& branch) {
    return refTarget(repo, "refs/heads/" + branch);
}

std::optional<git_oid> remoteTip(git_repository* repo, const std::string& branch) {
    return refTarget(repo, "refs/remotes/origin/" + branch);
}

void setRef(git_repository* repo, const std::string& name, const git_oid& oid, const std::string& message) {
    git_reference* ref = nullptr;
    check(git_reference_create(&ref, repo, name.c_str(), &oid, 1, message.c_str()), "Updating the playlist");
    git_reference_free(ref);
}

// After the first fetch of a repository made elsewhere: settle which branch
// the playlist is on, preferring its main or master.
void settleBranch(git_repository* repo) {
    if (!configString(repo, "bungalow.branch").empty()) return;
    std::string chosen;
    for (const char* candidate : {"main", "master"})
        if (remoteTip(repo, candidate)) {
            chosen = candidate;
            break;
        }
    if (chosen.empty()) {
        git_reference_iterator* it = nullptr;
        if (git_reference_iterator_glob_new(&it, repo, "refs/remotes/origin/*") == 0) {
            RefIterPtr owned(it);
            const char* name = nullptr;
            const std::string prefix = "refs/remotes/origin/";
            while (git_reference_next_name(&name, it) == 0) {
                const std::string branch = std::string(name).substr(prefix.size());
                if (branch != "HEAD") {
                    chosen = branch;
                    break;
                }
            }
        }
    }
    if (chosen.empty()) return; // nothing there yet
    setConfig(repo, "bungalow.branch", chosen);
    git_repository_set_head(repo, ("refs/heads/" + chosen).c_str());
}

// The playlist as the commit has it. A commit without playlist.xspf (a new
// repository's README, say) is an empty playlist named after the repository.
Playlist readPlaylist(git_repository* repo, const git_oid& commitId, const std::string& fallbackName) {
    git_commit* commit = nullptr;
    check(git_commit_lookup(&commit, repo, &commitId), "Reading the playlist");
    CommitPtr ownedCommit(commit);
    git_tree* tree = nullptr;
    check(git_commit_tree(&tree, commit), "Reading the playlist");
    TreePtr ownedTree(tree);

    Playlist playlist;
    playlist.name = fallbackName;
    const git_tree_entry* entry = git_tree_entry_byname(tree, GitPlaylistService::kPlaylistFile);
    if (entry && git_tree_entry_type(entry) == GIT_OBJECT_BLOB) {
        git_blob* blob = nullptr;
        check(git_blob_lookup(&blob, repo, git_tree_entry_id(entry)), "Reading the playlist");
        BlobPtr ownedBlob(blob);
        const std::string xml(static_cast<const char*>(git_blob_rawcontent(blob)),
                              static_cast<size_t>(git_blob_rawsize(blob)));
        std::string error;
        auto parsed = xspf::read(xml, &error);
        if (!parsed) throw std::runtime_error("playlist.xspf could not be read: " + error);
        playlist = std::move(*parsed);
    }
    playlist.revision = hex(commitId);
    return playlist;
}

SignaturePtr signatureFor(git_repository* repo, const std::string& name = {}, int64_t when = 0) {
    git_signature* signature = nullptr;
    if (!name.empty()) {
        // "Name <email>", or a name alone; git wants an email, so a name
        // alone gets Bungalow's.
        std::string who = trim(name);
        std::string email = "bungalow@localhost";
        const auto open = who.rfind('<');
        if (open != std::string::npos && who.back() == '>') {
            email = trim(who.substr(open + 1, who.size() - open - 2));
            who = trim(who.substr(0, open));
        }
        const git_time_t at = when > 0 ? static_cast<git_time_t>(when) : static_cast<git_time_t>(std::time(nullptr));
        if (git_signature_new(&signature, who.c_str(), email.c_str(), at, 0) == 0)
            return SignaturePtr(signature);
    }
    // The user's git identity (user.name, user.email), else Bungalow's.
    if (git_signature_default(&signature, repo) == 0) return SignaturePtr(signature);
    check(git_signature_now(&signature, "Bungalow", "bungalow@localhost"), "Signing the change");
    return SignaturePtr(signature);
}

// Commits `playlist` as playlist.xspf on top of `parents` (the first one's
// other files are kept), and moves the branch to it.
git_oid commitPlaylist(git_repository* repo, const std::string& branch, const Playlist& playlist,
                       const std::vector<git_oid>& parents, const std::string& message,
                       const git_signature* author = nullptr) {
    const std::string xml = xspf::write(playlist);
    git_oid blobId;
    check(git_blob_create_from_buffer(&blobId, repo, xml.data(), xml.size()), "Saving the playlist");

    std::vector<CommitPtr> parentCommits;
    for (const auto& id : parents) {
        git_commit* commit = nullptr;
        check(git_commit_lookup(&commit, repo, &id), "Saving the playlist");
        parentCommits.emplace_back(commit);
    }
    TreePtr baseTree;
    if (!parentCommits.empty()) {
        git_tree* tree = nullptr;
        check(git_commit_tree(&tree, parentCommits.front().get()), "Saving the playlist");
        baseTree.reset(tree);
    }
    git_treebuilder* builder = nullptr;
    check(git_treebuilder_new(&builder, repo, baseTree.get()), "Saving the playlist");
    BuilderPtr ownedBuilder(builder);
    check(git_treebuilder_insert(nullptr, builder, GitPlaylistService::kPlaylistFile, &blobId, GIT_FILEMODE_BLOB),
          "Saving the playlist");
    git_oid treeId;
    check(git_treebuilder_write(&treeId, builder), "Saving the playlist");
    git_tree* tree = nullptr;
    check(git_tree_lookup(&tree, repo, &treeId), "Saving the playlist");
    TreePtr ownedTree(tree);

    SignaturePtr committer = signatureFor(repo);
    std::vector<const git_commit*> parentPointers;
    for (const auto& commit : parentCommits) parentPointers.push_back(commit.get());
    git_oid commitId;
    check(git_commit_create(&commitId, repo, nullptr, author ? author : committer.get(), committer.get(), nullptr,
                            message.c_str(), tree, parentPointers.size(), parentPointers.data()),
          "Saving the playlist");
    setRef(repo, "refs/heads/" + branch, commitId, "bungalow: " + message);
    return commitId;
}

bool isAncestor(git_repository* repo, const git_oid& ancestor, const git_oid& of) {
    if (git_oid_equal(&ancestor, &of)) return true;
    return git_graph_descendant_of(repo, &of, &ancestor) == 1;
}

std::optional<git_oid> resolveRevision(git_repository* repo, const std::string& revision) {
    git_object* object = nullptr;
    if (git_revparse_single(&object, repo, revision.c_str()) < 0) return std::nullopt;
    ObjectPtr owned(object);
    git_object* commit = nullptr;
    if (git_object_peel(&commit, object, GIT_OBJECT_COMMIT) < 0) return std::nullopt;
    ObjectPtr ownedCommit(commit);
    return *git_object_id(commit);
}

RepoPtr initClone(const fs::path& path, const std::string& url) {
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    git_repository_init_options options = GIT_REPOSITORY_INIT_OPTIONS_INIT;
    options.flags = GIT_REPOSITORY_INIT_BARE | GIT_REPOSITORY_INIT_MKPATH;
    options.initial_head = "main";
    git_repository* repo = nullptr;
    check(git_repository_init_ext(&repo, path.u8string().c_str(), &options), "Making a copy of the playlist");
    RepoPtr owned(repo);
    git_remote* remote = nullptr;
    check(git_remote_create(&remote, repo, "origin", url.c_str()), "Making a copy of the playlist");
    git_remote_free(remote);
    return owned;
}

// Removes a folder, including the read-only files git keeps its objects in.
void removeTree(const fs::path& path) {
    std::error_code ec;
    if (!fs::exists(path, ec)) return;
    for (auto it = fs::recursive_directory_iterator(path, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec))
        fs::permissions(it->path(), fs::perms::owner_write, fs::perm_options::add, ec);
    fs::remove_all(path, ec);
    if (ec) throw std::runtime_error("The copy of the playlist could not be removed: " + ec.message());
}

uint64_t fnv1a(const std::string& text) {
    uint64_t hash = 14695981039346656037ull;
    for (unsigned char c : text) {
        hash ^= c;
        hash *= 1099511628211ull;
    }
    return hash;
}

std::string hostOf(std::string text) {
    text = trim(text);
    if (auto remote = GitRemote::parse(text); remote && !remote->isLocal()) return remote->host;
    if (auto remote = GitRemote::parse("https://" + text + "/x"); remote) return remote->host;
    return lower(text);
}

} // namespace

// ── Credentials ─────────────────────────────────────────────────────────────

struct GitPlaylistService::CredentialContext {
    const GitPlaylistService* service = nullptr;
    GitRemote remote;
    int sshAttempt = 0;
    bool triedPassword = false;
    std::vector<fs::path> keys;   // private keys in the SSH folder

    CredentialContext(const GitPlaylistService* s, GitRemote r) : service(s), remote(std::move(r)) {
        const fs::path& dir = service->config().sshDir;
        std::error_code ec;
        if (dir.empty()) return;
        for (const char* name : {"id_ed25519", "id_ecdsa", "id_rsa"})
            if (fs::exists(dir / name, ec)) keys.push_back(dir / name);
    }

    static int callback(git_credential** out, const char* /*url*/, const char* usernameFromUrl,
                        unsigned int allowed, void* payload) {
        auto* self = static_cast<CredentialContext*>(payload);
        const std::string user = usernameFromUrl && *usernameFromUrl ? usernameFromUrl
                                 : !self->remote.user.empty()        ? self->remote.user
                                                                     : "git";
        if (allowed & GIT_CREDENTIAL_SSH_KEY) {
            // The agent first, then each key that has no passphrase.
            while (self->sshAttempt <= static_cast<int>(self->keys.size())) {
                const int attempt = self->sshAttempt++;
                if (attempt == 0) {
                    if (git_credential_ssh_key_from_agent(out, user.c_str()) == 0) return 0;
                    continue;
                }
                const fs::path& key = self->keys[attempt - 1];
                fs::path publicKey = key;
                publicKey += ".pub";
                std::error_code ec;
                const std::string pub = fs::exists(publicKey, ec) ? publicKey.u8string() : std::string();
                if (git_credential_ssh_key_new(out, user.c_str(), pub.empty() ? nullptr : pub.c_str(),
                                               key.u8string().c_str(), nullptr) == 0)
                    return 0;
            }
        }
        if ((allowed & GIT_CREDENTIAL_USERPASS_PLAINTEXT) && !self->triedPassword) {
            self->triedPassword = true;
            Credentials credentials;
            if (self->service->credentialsFor(self->remote, credentials))
                return git_credential_userpass_plaintext_new(out, credentials.user.c_str(),
                                                             credentials.password.c_str());
        }
        if (allowed & GIT_CREDENTIAL_USERNAME) return git_credential_username_new(out, user.c_str());
        git_error_set_str(GIT_ERROR_NET,
                          (self->remote.isSsh()
                               ? "no SSH key was accepted (add yours to the SSH agent or the .ssh folder)"
                               : "the host wants a sign-in (sign in under Accounts)"));
        return GIT_EUSER;
    }
};

// ── The service ─────────────────────────────────────────────────────────────

GitPlaylistService::GitPlaylistService(Config config) : m_config(std::move(config)) {
    git_libgit2_init();
    loadCredentials();
}

GitPlaylistService::~GitPlaylistService() {
    git_libgit2_shutdown();
}

void GitPlaylistService::onUi(std::function<void()> task) const {
    if (m_config.ui) m_config.ui(std::move(task));
    else task();
}

void GitPlaylistService::onBackground(std::function<void()> task) const {
    if (m_config.background) m_config.background(std::move(task));
    else task();
}

void GitPlaylistService::loadCredentials() {
    if (!m_config.loadSecret) return;
    const auto json = nlohmann::json::parse(m_config.loadSecret("git-https"), nullptr, false);
    if (!json.is_object()) return;
    std::lock_guard<std::mutex> lock(m_credentialsMutex);
    for (const auto& [host, value] : json.items())
        if (value.is_object() && value.contains("user") && value.contains("password"))
            m_credentials[host] = {value.value("user", ""), value.value("password", "")};
}

void GitPlaylistService::saveCredentials() const {
    if (!m_config.saveSecret) return;
    nlohmann::json json = nlohmann::json::object();
    {
        std::lock_guard<std::mutex> lock(m_credentialsMutex);
        for (const auto& [host, credentials] : m_credentials)
            json[host] = {{"user", credentials.user}, {"password", credentials.password}};
    }
    m_config.saveSecret("git-https", json.empty() ? std::string() : json.dump());
}

void GitPlaylistService::login(std::function<void(const SPSession&)> onSuccess,
                               std::function<void(const std::string&)> onError) {
    std::vector<Field> fields = {
        {"Host", "", "The host of the repositories, e.g. gitlab.com"},
        {"User name", "", ""},
        {"Password or access token", "", "An access token with read and write access to repositories"},
    };
    if (!m_config.ask || !m_config.ask("Sign in to a git host", fields)) {
        onUi([onError] { if (onError) onError("Signing in was cancelled."); });
        return;
    }
    const std::string host = hostOf(fields[0].value);
    if (host.empty() || trim(fields[2].value).empty()) {
        onUi([onError] { if (onError) onError("Fill in the host and the password or token."); });
        return;
    }
    {
        std::lock_guard<std::mutex> lock(m_credentialsMutex);
        m_credentials[host] = {trim(fields[1].value), trim(fields[2].value)};
    }
    saveCredentials();
    const SPSession session = getSession();
    onUi([onSuccess, session] { if (onSuccess) onSuccess(session); });
}

void GitPlaylistService::logout() {
    {
        std::lock_guard<std::mutex> lock(m_credentialsMutex);
        m_credentials.clear();
    }
    saveCredentials();
}

bool GitPlaylistService::isLoggedIn() const {
    std::lock_guard<std::mutex> lock(m_credentialsMutex);
    return !m_credentials.empty();
}

SPSession GitPlaylistService::getSession() const {
    std::lock_guard<std::mutex> lock(m_credentialsMutex);
    if (m_credentials.empty()) return {};
    const auto& [host, credentials] = *m_credentials.begin();
    SPUser user;
    user.id = (credentials.user.empty() ? std::string() : credentials.user + "@") + host;
    user.name = user.id;
    return SPSession(user, getId());
}

bool GitPlaylistService::credentialsFor(const GitRemote& remote, Credentials& out) const {
    std::lock_guard<std::mutex> lock(m_credentialsMutex);
    const auto found = m_credentials.find(remote.host);
    if (found == m_credentials.end()) return false;
    out = found->second;
    return true;
}

// ── Hosting ─────────────────────────────────────────────────────────────────

int GitPlaylistService::matchRemote(const GitRemote& remote) const {
    // Radicle's repositories are reached through its own tools (RadiclePlaylistService).
    return remote.isRadicle() ? 0 : 1;
}

int GitPlaylistService::matchUri(const std::string& uri) const {
    const auto remote = GitPlaylistUri::remote(uri);
    return remote ? matchRemote(*remote) : 0;
}

service::PlaylistService::Features GitPlaylistService::getFeatures() const {
    Features features = Versioned;
    if (!base().empty()) features |= CreatesPlaylists | Forks;
    if (supportsMergeRequests()) features |= MergeRequests;
    return features;
}

std::optional<GitRemote> GitPlaylistService::remoteOf(const std::string& uri) const {
    auto remote = GitPlaylistUri::remote(uri);
    if (remote && matchRemote(*remote) > 0) return remote;
    return std::nullopt;
}

fs::path GitPlaylistService::clonePath(const GitRemote& remote) const {
    char suffix[17];
    std::snprintf(suffix, sizeof suffix, "%016llx", static_cast<unsigned long long>(fnv1a(remote.key())));
    return m_config.cacheDir / (gitRepositoryName(remote.name()) + "-" + suffix);
}

bool GitPlaylistService::ownsRemote(const GitRemote& remote) const {
    const std::string userBase = base();
    if (userBase.empty()) return false;
    const auto probe = GitRemote::parse(joinGitBase(userBase, "probe"));
    if (!probe) return false;
    std::string prefix = probe->key();
    prefix.resize(prefix.size() - std::string("probe").size());
    const std::string key = remote.key();
    return key.size() > prefix.size() && key.compare(0, prefix.size(), prefix) == 0 &&
           key.find('/', prefix.size()) == std::string::npos;
}

bool GitPlaylistService::isOwn(const GitRemote& remote) const {
    if (ownsRemote(remote)) return true;
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = openClone(clonePath(remote));
    return repo && configBool(repo.get(), "bungalow.own");
}

std::vector<service::PlaylistService::Playlist> GitPlaylistService::getPlaylists() {
    std::vector<Playlist> out;
    std::error_code ec;
    if (!fs::is_directory(m_config.cacheDir, ec)) return out;
    std::lock_guard<std::mutex> lock(m_mutex);
    for (const auto& entry : fs::directory_iterator(m_config.cacheDir, ec)) {
        RepoPtr repo = openClone(entry.path());
        if (!repo || !configBool(repo.get(), "bungalow.own")) continue;
        const std::string url = originUrl(repo.get());
        const auto tip = localTip(repo.get(), branchOf(repo.get()));
        const auto remote = GitRemote::parse(url);
        if (url.empty() || !tip || !remote || matchRemote(*remote) <= 0) continue;
        try {
            Playlist playlist = readPlaylist(repo.get(), *tip, remote->name());
            playlist.uri = GitPlaylistUri::make(url);
            out.push_back(std::move(playlist));
        } catch (const std::exception&) {
            // A clone that can't be read is left out.
        }
    }
    return out;
}

std::optional<service::PlaylistService::Playlist> GitPlaylistService::getPlaylist(const std::string& uri) {
    const auto remote = remoteOf(uri);
    if (!remote) return std::nullopt;
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = openClone(clonePath(*remote));
    if (!repo) return std::nullopt;
    const auto tip = localTip(repo.get(), branchOf(repo.get()));
    if (!tip) return std::nullopt;
    Playlist playlist = readPlaylist(repo.get(), *tip, remote->name());
    playlist.uri = uri;
    return playlist;
}

service::PlaylistService::Permissions GitPlaylistService::getPermissions(const std::string& uri) const {
    const auto remote = remoteOf(uri);
    if (!remote) return None;
    // Deleting only ever forgets the copy here, so any playlist may be.
    Permissions permissions = Read | Share | Delete;
    if (!base().empty()) permissions |= Fork;
    if (isOwn(*remote)) permissions |= Write;
    return permissions;
}

std::string GitPlaylistService::createPlaylist(const std::string& name) {
    policy::checkName(name);
    const std::string userBase = base();
    if (userBase.empty())
        throw std::runtime_error("Choose where your playlists are hosted in Settings first.");
    const std::string slug = gitRepositoryName(name);
    std::lock_guard<std::mutex> lock(m_mutex);
    // A name of its own, among the repositories known here.
    std::string url;
    std::optional<GitRemote> remote;
    std::error_code ec;
    for (int n = 1;; ++n) {
        url = joinGitBase(userBase, n == 1 ? slug : slug + "-" + std::to_string(n));
        remote = GitRemote::parse(url);
        if (!remote) throw std::runtime_error("The playlist host in Settings is not a repository URL: " + userBase);
        if (!fs::exists(clonePath(*remote), ec)) break;
    }
    RepoPtr repo = initClone(clonePath(*remote), url);
    setConfig(repo.get(), "bungalow.own", true);
    setConfig(repo.get(), "bungalow.branch", std::string("main"));
    Playlist playlist;
    playlist.name = name;
    playlist.owner = m_config.owner ? m_config.owner() : std::string();
    commitPlaylist(repo.get(), "main", playlist, {}, "Create playlist \"" + name + "\"");
    return GitPlaylistUri::make(url);
}

void GitPlaylistService::prepareClone(const GitRemote& remote, bool own, const std::string& branch) {
    std::lock_guard<std::mutex> lock(m_mutex);
    const fs::path path = clonePath(remote);
    RepoPtr repo = openClone(path);
    if (!repo) repo = initClone(path, remote.url);
    if (own) setConfig(repo.get(), "bungalow.own", true);
    if (!branch.empty()) {
        setConfig(repo.get(), "bungalow.branch", branch);
        git_repository_set_head(repo.get(), ("refs/heads/" + branch).c_str());
    }
}

void GitPlaylistService::setOwn(const GitRemote& remote, bool own) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = openClone(clonePath(remote));
    if (repo && configBool(repo.get(), "bungalow.own") != own) setConfig(repo.get(), "bungalow.own", own);
}

void GitPlaylistService::writeStarterRepository(const fs::path& dir, const Playlist& playlist,
                                                const std::string& message) {
    git_repository_init_options options = GIT_REPOSITORY_INIT_OPTIONS_INIT;
    options.flags = GIT_REPOSITORY_INIT_MKPATH;
    options.initial_head = "main";
    git_repository* repo = nullptr;
    check(git_repository_init_ext(&repo, dir.u8string().c_str(), &options), "Making the playlist's repository");
    RepoPtr owned(repo);
    commitPlaylist(repo, "main", playlist, {}, message);
    // The working copy too, so the tools see a clean checkout.
    git_checkout_options checkout = GIT_CHECKOUT_OPTIONS_INIT;
    checkout.checkout_strategy = GIT_CHECKOUT_FORCE;
    check(git_checkout_head(repo, &checkout), "Making the playlist's repository");
}

void GitPlaylistService::removeFolder(const fs::path& dir) {
    removeTree(dir);
}

void GitPlaylistService::deletePlaylist(const std::string& uri) {
    const auto remote = remoteOf(uri);
    if (!remote) throw std::runtime_error("Not a git playlist: " + uri);
    std::lock_guard<std::mutex> lock(m_mutex);
    removeTree(clonePath(*remote));
}

std::string GitPlaylistService::applyChanges(const std::string& uri, const std::vector<PlaylistChange>& changes,
                                             const std::string& message) {
    const auto remote = remoteOf(uri);
    if (!remote) throw std::runtime_error("Not a git playlist: " + uri);
    if (!isOwn(*remote))
        throw std::runtime_error("This playlist isn't yours to change. Fork it to make a copy of your own.");
    policy::checkChanges(changes, message);
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = requireClone(clonePath(*remote));
    const std::string branch = branchOf(repo.get());
    const auto tip = localTip(repo.get(), branch);
    if (!tip) throw std::runtime_error("This playlist hasn't been fetched yet.");
    Playlist playlist = readPlaylist(repo.get(), *tip, remote->name());
    if (!playlist::applyChanges(playlist, changes))
        throw std::runtime_error("The playlist has changed; the change no longer fits it.");
    policy::checkSize(playlist);
    const git_oid id = commitPlaylist(repo.get(), branch, playlist, {*tip},
                                      message.empty() ? describe(changes) : message);
    return hex(id);
}

std::string GitPlaylistService::getHead(const std::string& uri) {
    const auto remote = remoteOf(uri);
    if (!remote) return {};
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = openClone(clonePath(*remote));
    if (!repo) return {};
    const auto tip = localTip(repo.get(), branchOf(repo.get()));
    return tip ? hex(*tip) : std::string();
}

std::vector<service::PlaylistService::PlaylistRevision>
GitPlaylistService::getRevisions(const std::string& uri, const std::string& since, int limit) {
    std::vector<PlaylistRevision> revisions;
    const auto remote = remoteOf(uri);
    if (!remote || limit <= 0) return revisions;
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = openClone(clonePath(*remote));
    if (!repo) return revisions;
    const auto tip = localTip(repo.get(), branchOf(repo.get()));
    if (!tip) return revisions;
    const auto stop = since.empty() ? std::nullopt : resolveRevision(repo.get(), since);

    git_revwalk* walk = nullptr;
    check(git_revwalk_new(&walk, repo.get()), "Reading the history");
    WalkPtr ownedWalk(walk);
    git_revwalk_sorting(walk, GIT_SORT_TOPOLOGICAL | GIT_SORT_TIME);
    check(git_revwalk_push(walk, &*tip), "Reading the history");
    if (stop) git_revwalk_hide(walk, &*stop);

    git_oid id;
    while (static_cast<int>(revisions.size()) < limit && git_revwalk_next(&id, walk) == 0) {
        git_commit* commit = nullptr;
        check(git_commit_lookup(&commit, repo.get(), &id), "Reading the history");
        CommitPtr owned(commit);
        PlaylistRevision revision;
        revision.id = hex(id);
        for (unsigned i = 0; i < git_commit_parentcount(commit); ++i)
            revision.parents.push_back(hex(*git_commit_parent_id(commit, i)));
        // When and by whom the change was made: the author, not the committer
        // (who may have received it later).
        revision.timestamp = static_cast<int64_t>(git_commit_time(commit));
        if (const git_signature* author = git_commit_author(commit)) {
            revision.author = author->name ? author->name : "";
            revision.timestamp = static_cast<int64_t>(author->when.time);
        }
        revision.message = trim(git_commit_message(commit) ? git_commit_message(commit) : "");
        // What the revision changed: its playlist against its first parent's.
        const Playlist after = readPlaylist(repo.get(), id, remote->name());
        Playlist before;
        if (git_commit_parentcount(commit) > 0)
            before = readPlaylist(repo.get(), *git_commit_parent_id(commit, 0), remote->name());
        revision.changes = diff(before, after);
        revisions.push_back(std::move(revision));
    }
    return revisions;
}

std::optional<service::PlaylistService::Playlist> GitPlaylistService::getSnapshot(const std::string& uri,
                                                                                  const std::string& revision) {
    const auto remote = remoteOf(uri);
    if (!remote) return std::nullopt;
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = openClone(clonePath(*remote));
    if (!repo) return std::nullopt;
    const auto id = revision.empty() ? localTip(repo.get(), branchOf(repo.get())) : resolveRevision(repo.get(), revision);
    if (!id) return std::nullopt;
    Playlist playlist = readPlaylist(repo.get(), *id, remote->name());
    playlist.uri = uri;
    return playlist;
}

std::string GitPlaylistService::receiveRevisions(const std::string& uri,
                                                 const std::vector<PlaylistRevision>& revisions) {
    const auto remote = remoteOf(uri);
    if (!remote) throw std::runtime_error("Not a git playlist: " + uri);
    if (!isOwn(*remote))
        throw std::runtime_error("This playlist isn't yours to change. Fork it to make a copy of your own.");
    for (const auto& revision : revisions) policy::checkChanges(revision.changes, revision.message);
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = requireClone(clonePath(*remote));
    const std::string branch = branchOf(repo.get());
    auto tip = localTip(repo.get(), branch);
    Playlist playlist = tip ? readPlaylist(repo.get(), *tip, remote->name()) : Playlist();
    for (const auto& revision : revisions) {
        // Each change as made, or where its items are now when that doesn't fit.
        for (const auto& change : revision.changes) {
            Playlist before = playlist;
            if (!applyChange(playlist, change)) replayChange(playlist, change, before);
        }
        SignaturePtr author = signatureFor(repo.get(), revision.author, revision.timestamp);
        std::vector<git_oid> parents;
        if (tip) parents.push_back(*tip);
        tip = commitPlaylist(repo.get(), branch, playlist, parents,
                             revision.message.empty() ? describe(revision.changes) : revision.message, author.get());
    }
    return tip ? hex(*tip) : std::string();
}

// ── Exchanging commits ──────────────────────────────────────────────────────

void GitPlaylistService::fetch(const fs::path& clone, const GitRemote& remote) const {
    RepoPtr repo = requireClone(clone);
    git_remote* origin = nullptr;
    check(git_remote_lookup(&origin, repo.get(), "origin"), "Fetching the playlist");
    RemotePtr owned(origin);
    CredentialContext context(this, remote);
    git_fetch_options options = GIT_FETCH_OPTIONS_INIT;
    options.callbacks.credentials = &CredentialContext::callback;
    options.callbacks.payload = &context;
    check(git_remote_fetch(origin, nullptr, &options, "bungalow: fetch"), "Fetching " + remote.url);
}

void GitPlaylistService::push(const fs::path& clone, const GitRemote& remote, const std::string& branch) const {
    RepoPtr repo = requireClone(clone);
    git_remote* origin = nullptr;
    check(git_remote_lookup(&origin, repo.get(), "origin"), "Sending the playlist");
    RemotePtr owned(origin);
    CredentialContext context(this, remote);
    git_push_options options = GIT_PUSH_OPTIONS_INIT;
    options.callbacks.credentials = &CredentialContext::callback;
    options.callbacks.payload = &context;
    // A ref the server refuses (someone else pushed first) fails the push.
    options.callbacks.push_update_reference = [](const char* refname, const char* status, void*) -> int {
        if (!status) return 0;
        git_error_set_str(GIT_ERROR_NET, (std::string(refname) + " was refused: " + status).c_str());
        return GIT_EUSER;
    };
    const std::string spec = "refs/heads/" + branch + ":refs/heads/" + branch;
    char* specs[] = {const_cast<char*>(spec.c_str())};
    const git_strarray refspecs = {specs, 1};
    check(git_remote_push(origin, &refspecs, &options), "Sending the playlist to " + remote.url);
}

bool GitPlaylistService::sync(const std::string& uri) {
    const auto remote = remoteOf(uri);
    if (!remote) throw std::runtime_error("Not a git playlist: " + uri);
    const fs::path clone = clonePath(*remote);
    const bool own = isOwn(*remote);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!openClone(clone)) {
            RepoPtr repo = initClone(clone, remote->url);
            if (ownsRemote(*remote)) setConfig(repo.get(), "bungalow.own", true);
        }
    }

    bool changed = false;
    std::string fetchError;
    for (int attempt = 0; attempt < 3; ++attempt) {
        // Fetching only adds objects and remote-tracking refs, so it needn't
        // hold up reads.
        fetchError.clear();
        try {
            fetch(clone, *remote);
        } catch (const std::exception& e) {
            fetchError = e.what();
        }

        bool needPush = false;
        bool remoteMissing = false;
        std::string branch;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            RepoPtr repo = requireClone(clone);
            settleBranch(repo.get());
            branch = branchOf(repo.get());
            const auto local = localTip(repo.get(), branch);
            const auto theirs = remoteTip(repo.get(), branch);
            if (!fetchError.empty()) {
                // A new playlist of the user's that was never sent: its
                // repository may not exist yet.
                if (!(own && local && !theirs)) throw std::runtime_error(fetchError);
                remoteMissing = true;
                needPush = true;
            } else if (!theirs && !local) {
                throw std::runtime_error("The repository " + remote->url + " has no playlist yet.");
            } else if (!theirs) {
                needPush = own;
            } else if (!local) {
                setRef(repo.get(), "refs/heads/" + branch, *theirs, "bungalow: first fetch");
                changed = true;
            } else if (!git_oid_equal(&*local, &*theirs)) {
                if (isAncestor(repo.get(), *local, *theirs)) {
                    setRef(repo.get(), "refs/heads/" + branch, *theirs, "bungalow: fast-forward");
                    changed = true;
                } else if (isAncestor(repo.get(), *theirs, *local)) {
                    needPush = own;
                } else {
                    // Changed on both sides: replay the user's changes onto theirs.
                    git_oid baseId;
                    Playlist base;
                    if (git_merge_base(&baseId, repo.get(), &*local, &*theirs) == 0)
                        base = readPlaylist(repo.get(), baseId, remote->name());
                    const Playlist ours = readPlaylist(repo.get(), *local, remote->name());
                    const Playlist theirsPlaylist = readPlaylist(repo.get(), *theirs, remote->name());
                    const Playlist merged = merge(base, ours, theirsPlaylist);
                    commitPlaylist(repo.get(), branch, merged, {*local, *theirs},
                                   "Merge changes from " + remote->url);
                    changed = true;
                    needPush = own;
                }
            }
        }
        if (!needPush) return changed;

        try {
            if (remoteMissing) createRemoteRepository(*remote, "");
            push(clone, *remote, branch);
            return changed;
        } catch (const std::exception&) {
            // Someone else's commits got there first: fetch and merge again.
            if (attempt == 2 || remoteMissing) throw;
        }
    }
    return changed;
}

void GitPlaylistService::createRemoteRepository(const GitRemote& remote, const std::string&) {
    if (!remote.isLocal()) return; // the host makes it on the first push
    std::error_code ec;
    const fs::path path = fs::u8path(remote.path);
    if (fs::exists(path / "HEAD", ec)) return;
    git_repository_init_options options = GIT_REPOSITORY_INIT_OPTIONS_INIT;
    options.flags = GIT_REPOSITORY_INIT_BARE | GIT_REPOSITORY_INIT_MKPATH;
    options.initial_head = "main";
    git_repository* repo = nullptr;
    check(git_repository_init_ext(&repo, path.u8string().c_str(), &options), "Making the repository " + remote.url);
    git_repository_free(repo);
}

std::string GitPlaylistService::forkRemoteRepository(const GitRemote& source) {
    const std::string userBase = base();
    if (userBase.empty()) throw std::runtime_error("Choose where your playlists are hosted in Settings first.");
    std::string url = joinGitBase(userBase, gitRepositoryName(source.name()));
    const auto remote = GitRemote::parse(url);
    if (remote && remote->key() == source.key())
        url = joinGitBase(userBase, gitRepositoryName(source.name()) + "-fork");
    return url;
}

std::string GitPlaylistService::openMergeRequest(const GitRemote& fork, const GitRemote& upstream, const std::string&,
                                                 const std::string&, const std::string&, const std::string&) {
    throw std::runtime_error((upstream.isLocal() ? std::string("A folder") : upstream.host) +
                             " takes no pull requests from Bungalow. Ask the owner of " + upstream.url +
                             " to pull from " + fork.url + ".");
}

std::string GitPlaylistService::forkPlaylist(const std::string& uri) {
    const auto source = remoteOf(uri);
    if (!source) throw std::runtime_error("Not a git playlist: " + uri);
    if (!getPlaylist(uri)) sync(uri); // not fetched yet

    const std::string url = forkRemoteRepository(*source);
    const auto fork = GitRemote::parse(url);
    if (!fork) throw std::runtime_error("The fork's URL is not a repository URL: " + url);
    const std::string forkUri = GitPlaylistUri::make(url);
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        const fs::path forkClone = clonePath(*fork);
        if (openClone(forkClone)) return forkUri; // forked before
        RepoPtr sourceRepo = requireClone(clonePath(*source));
        const std::string branch = branchOf(sourceRepo.get());
        sourceRepo.reset();

        // The fork starts as the source's history, copied from its clone.
        RepoPtr repo = initClone(forkClone, url);
        setConfig(repo.get(), "bungalow.own", true);
        setConfig(repo.get(), "bungalow.branch", branch);
        setConfig(repo.get(), "bungalow.upstream", source->url);
        git_repository_set_head(repo.get(), ("refs/heads/" + branch).c_str());
        git_remote* copy = nullptr;
        check(git_remote_create_anonymous(&copy, repo.get(), clonePath(*source).u8string().c_str()),
              "Forking the playlist");
        RemotePtr ownedCopy(copy);
        const std::string spec = "+refs/heads/" + branch + ":refs/heads/" + branch;
        char* specs[] = {const_cast<char*>(spec.c_str())};
        const git_strarray refspecs = {specs, 1};
        git_fetch_options options = GIT_FETCH_OPTIONS_INIT;
        check(git_remote_fetch(copy, &refspecs, &options, "bungalow: fork"), "Forking the playlist");
    }
    // Send it to its repository now if that works; otherwise when it is next synced.
    try {
        sync(forkUri);
    } catch (const std::exception&) {
    }
    return forkUri;
}

std::string GitPlaylistService::upstreamOf(const std::string& uri) const {
    const auto remote = remoteOf(uri);
    if (!remote) return {};
    std::lock_guard<std::mutex> lock(m_mutex);
    RepoPtr repo = openClone(clonePath(*remote));
    if (!repo) return {};
    const std::string url = configString(repo.get(), "bungalow.upstream");
    return url.empty() ? std::string() : GitPlaylistUri::make(url);
}

std::string GitPlaylistService::requestMerge(const std::string& uri, const std::string& title,
                                             const std::string& body) {
    const auto fork = remoteOf(uri);
    if (!fork) throw std::runtime_error("Not a git playlist: " + uri);
    const std::string upstreamUri = upstreamOf(uri);
    const auto upstream = GitPlaylistUri::remote(upstreamUri);
    if (!upstream) throw std::runtime_error("This playlist isn't a fork of another one.");
    sync(uri); // the changes have to be there to be proposed
    std::string branch;
    std::string upstreamBranch;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        RepoPtr repo = requireClone(clonePath(*fork));
        branch = branchOf(repo.get());
        RepoPtr upstreamRepo = openClone(clonePath(*upstream));
        upstreamBranch = upstreamRepo ? branchOf(upstreamRepo.get()) : branch;
    }
    return openMergeRequest(*fork, *upstream, branch, upstreamBranch, title, body);
}

} // namespace playlist
} // namespace space

#endif // BUNGALOW_GIT

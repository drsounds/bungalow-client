---
title: Playlists
sidebar_position: 7
---

# Playlists

A playlist lives in a **playlist service**. The service decides where the
playlist is kept, who may change it, and whether it keeps a history. The
client and its views never touch a playlist's storage directly. They read it
from the service that hosts its URI and send every edit to that service as a
list of **changes**.

The design follows the Java client's `PlaylistService` and
`LocalPlaylistService`, with two additions: playlists are based on changes
and revisions, and a service may be event sourced like git.

| Service | Hosts | URIs |
|---------|-------|------|
| `playlist::LocalPlaylistService` | the user's playlists in the library database, and federated links shared with them | `musik:federated:…` ([RFC-0001](../specs/rfc-0001-universal-playlist-sharing.md)) |
| `playlist::GitPlaylistService` | playlists in git repositories on any host, or in a folder | `musik:playlist:git:<base62 URL>` ([RFC-0003](../specs/rfc-0003-git-playlists.md)) |
| `playlist::GitHubPlaylistService` | the same, for github.com, with forks and pull requests through GitHub's API | the same |
| `playlist::RadiclePlaylistService` | playlists on [Radicle](https://radicle.xyz), the peer-to-peer network for git repositories | the same, for `rad://<RID>` URLs |
| a plugin's | anything: C++ through `IPlaylistService`, Python by overriding the playlist methods of `bungalow.Service` | its own |

## The `PlaylistService` capability

`service::PlaylistService` is an aspect of `service::Service`, like
`MusicCatalogueService`. A service that hosts playlists derives from it
(`public virtual Service`), and `ServiceManager::getServices<PlaylistService>()`
finds them all. `playlist::playlistServiceFor(services, uri)` picks the one for
a URI: the one whose `matchUri(uri)` is highest. That is how a service for one
git host outranks the one for any git repository.

| Group | Methods |
|-------|---------|
| Hosting | `matchUri`, `getFeatures`, `getPlaylists` (the user's own), `getPlaylist` |
| Authorization | `getPermissions`, `can`, `authorize` |
| Editing | `createPlaylist`, `deletePlaylist`, `applyChanges`; the conveniences `rename`, `insertItems`, `insertRefs`, `removeRows`, `moveRows` build changes and apply them |
| Revisions | `getHead`, `getRevisions`, `getSnapshot`, `receiveRevisions`, `sync` |
| Sharing | `forkPlaylist`, `requestMerge` |

Only `matchUri` and `getPlaylist` are required. The rest have defaults: an
optional method a service doesn't override throws "… can't …". `getFeatures()`
says which groups a service offers: `CreatesPlaylists`, `Versioned` (event
sourced: history, snapshots, sync), `Forks` and `MergeRequests`.

### Authorization

`getPermissions(uri)` returns what the user may do with a playlist, as flags:
`Read`, `Write`, `Delete`, `Share` and `Fork`. The views ask before they offer
an action. A playlist the user can't write shows "(read-only)" or "shared by
*owner*", and offers **Fork** instead of editing. `authorize(uri, wanted, done)`
asks for what is missing. By default it signs in through the service's
`AuthAspect`. A service overrides both to match its host's rules.

### Threading

Reads, permissions and edits are called on the UI thread. They work on what
the service holds locally and must not wait on the network. `sync`,
`forkPlaylist` and `requestMerge` may wait on the network, and are called on
the playlist worker thread (`AppContext::playlistExecutor()`). So is
`createPlaylist` for a versioned service, which may publish the repository
as it makes it. A service called from both threads guards its own state.

## Changes and revisions

`playlist/Playlist.h` is the model every service shares.

- A `Playlist` is a URI, name, description, owner, the revision it is at, and
  its `PlaylistItem`s (a URI plus title, creator and duration for display).
- A `PlaylistChange` is one edit: `Rename`, `Describe`, `Insert` (items
  before a position), `Remove` (count items at a position) or `Move` (count
  items at a position, put back at a destination in the list without them).
  A removal or move may name the items it means. It then applies only where
  it finds them, and can be replayed onto a playlist that has changed since.
- A `PlaylistRevision` is the changes made at once, with an id, parents,
  author, time and message.

The functions on the model:

| Function | Does |
|----------|------|
| `applyChange`, `applyChanges` | apply strictly: false, with nothing changed, when a change doesn't fit |
| `replayChange` | apply tolerantly: an insertion lands after the item it was made after, and a removal or move finds its items by URI |
| `diff(from, to)` | the changes that turn one playlist into the other (a rename, a description, and removals and insertions from a longest common subsequence) |
| `merge(base, ours, theirs)` | a three-way merge: our changes since `base`, replayed onto theirs |
| `removeRows`, `moveRows` | the changes for a selection of rows, as the views make them |
| `describe` | a commit message for changes ("Add 2 items, remove 1 item") |
| `toJson`, `…FromJson` | the JSON form plugins and the git service exchange |

Since merges replay changes instead of comparing lines, two people changing a
playlist never cause a conflict that someone has to resolve by hand. An
insertion stays next to the item it was made after, a removal removes the
item it meant wherever that item has moved, and a removal of something the
other side already removed does nothing.

## The local service

`LocalPlaylistService` (`bungalow.local.playlists`) wraps what the client
always did: the `playlists` table in the library database. It hosts every
federated link (`matchUri` is 1 for any UPSL). The user's own playlists, whose
links are hosted links in the database, may be read, written, deleted, shared
and forked. A link that embeds its playlist may be read, shared and forked:
forking copies it into a new playlist of the user's. `applyChanges` loads the
playlist, applies the changes strictly, and writes the items, name and
description back. The local service is not versioned.

`playlist::RootlistManager` now manages only the **rootlist**, the user's
ordered list of playlists in the sidebar. It adds, renames, moves and removes
nodes, and never touches a playlist's contents. A node can point at a
playlist in any service, so the sidebar can list local playlists, git
playlists and a plugin's side by side.

## The git service

`GitPlaylistService` (`bungalow.git.playlists`) hosts each playlist in its own
git repository, using libgit2. That makes git hosting a decentralized way to
share playlists: anyone can host one, on any git host or in a shared folder,
and anyone with read access can open it, subscribe to it or fork it.

- **The repository**: `playlist.xspf` at the root holds the playlist as
  [XSPF](https://xspf.org/). The title is the name, the creator is the owner,
  the annotation is the description, and each `<track>` has a `<location>`
  with the item's URI as it is (`musik:isrc:…`, `bungalow:…`). Every change is
  a commit. Other files in the repository are kept.
- **The URI**: `musik:playlist:git:` followed by the repository URL in base62
  ([RFC-0003](../specs/rfc-0003-git-playlists.md)). HTTPS, SSH (`ssh://` or
  `git@host:path`), `git://`, `file://` and plain folder paths all work.
- **The playlist host**: the **Playlist host** setting (`playlistHost`) is
  where the user's own playlists are made, such as `git@github.com:alice`,
  `https://git.example.org/alice` or `D:\Playlists`. A new playlist becomes
  `<host>/<name>.git`. Left empty, new playlists are local.
- **Clones**: the service keeps a bare clone of every repository it has
  opened in `<user data>/playlists/git/`. Commits are built directly from
  trees, so there is no working copy. Repository config keys record whether
  the playlist is the user's (`bungalow.own`), its branch (`bungalow.branch`)
  and the playlist it was forked from (`bungalow.upstream`).
- **Sync**: opening a playlist pulls it. `sync` fetches, fast-forwards or
  merges with `playlist::merge` in a merge commit, then pushes when the
  playlist is the user's. It retries when someone else pushed first. The
  first push of a new playlist creates its repository: in a folder, the
  service runs `git init --bare`; on GitHub, it uses the API; other hosts
  (GitLab, Gitea and others) create it on push.
- **History**: `getRevisions` walks the commits. A revision's changes are the
  diff from its first parent, its author and time are the commit author's,
  and **History** in the playlist view can restore any revision as a new
  change. `receiveRevisions` commits revisions made elsewhere, keeping their
  authors and times.
- **Credentials**: SSH uses the user's agent, then `id_ed25519`, `id_ecdsa`
  and `id_rsa` in `~/.ssh`, and checks the host against `known_hosts`. HTTPS
  uses the user name and token the user signs in with for each host. These
  are kept encrypted in `<user data>/playlists/secrets/`. Public repositories
  need no credentials to be read.
- **Removing** a git playlist from the sidebar forgets the clone. It never
  deletes the repository.

### Forks and merge requests

A playlist the user can't write can be **forked**. The fork is a new
repository next to the user's playlist host, with the original's history. It
remembers where it came from, and the user can change it freely. **Propose
changes** then asks the original's host to merge the fork, where the host
supports that.

Each git host can have a subclass that provides its own features through
protected hooks:

| Hook | Generic git | `GitHubPlaylistService` | `RadiclePlaylistService` |
|------|-------------|-------------------------|--------------------------|
| `matchRemote` | 1 for any repository libgit2 reaches (not `rad://`) | 10 for github.com | 10 for `rad://` |
| `ownsRemote` | under the playlist host | that, or owned by the signed-in GitHub user | the user's own namespace; delegates are learnt on fetch |
| `credentialsFor` | the HTTPS sign-in for the host | the GitHub token | n/a: Radicle signs with the user's key |
| `fetch`, `push` | libgit2 | libgit2 | Radicle's `git` remote helper and `rad sync` |
| `createRemoteRepository` | `git init --bare` for a folder; otherwise left to the push | `POST /user/repos` (or the organisation's) | n/a: `createPlaylist` publishes with `rad init` |
| `forkRemoteRepository` | a repository named after the source, next to the playlist host | `POST /repos/{owner}/{repo}/forks` | the user's namespace, `rad://<RID>/<NID>` |
| `openMergeRequest` | an error that names the fork to pull from | `POST /repos/{owner}/{repo}/pulls`, returning the pull request's URL | a Radicle patch (`git push … refs/patches`) |

Supporting GitLab or Gitea means writing one more subclass and registering it
in `app::registerPlaylistServices`.

### Radicle

`RadiclePlaylistService` (`bungalow.radicle.playlists`) hosts playlists on
[Radicle](https://radicle.xyz), where there is no host at all: repositories
are kept by the user's node and by the peers that seed them, and every change
is signed with the user's key. A Radicle repository is named by its
repository id (RID, `rad:z…`) and is reached as the git remote `rad://<RID>`,
so a Radicle playlist is an ordinary git playlist (RFC-0003) whose URL is
`rad://<RID>`.

- **Publishing**: with the **Playlist host** set to `rad`, a new playlist is
  published with `rad init`, with the user as the repository's delegate.
  Pasting a RID (`rad:z…`) or a `rad://` URL into **New playlist**
  subscribes to that playlist.
- **Namespaces**: each peer keeping a copy has a namespace in the repository,
  `rad://<RID>/<NID>`. `rad://<RID>` is the canonical playlist, the one the
  delegates agree on. The user may change it when they are a delegate, which
  the service asks `rad inspect --delegates` on every fetch. Otherwise they
  can **fork** it, which makes their own namespace; any peer's namespace can
  be opened too.
- **Proposing changes** opens a Radicle patch from the user's namespace and
  returns its address on `app.radicle.xyz`.
- **Transport**: libgit2 can't use git remote helpers, so commits move with
  Radicle's own tools (`service::runProcess`): `rad sync` exchanges the
  repository between the node and the network, and `git` with Radicle's
  remote helper moves commits between the service's clone
  (`<user data>/playlists/radicle/`) and the node's storage. Reading, editing,
  history and merging are the git service's, on the clone. Being offline is
  normal on a peer-to-peer network, so a sync that reaches no peers still
  uses what the node has.
- **Setup**: Radicle installed, with an identity (`rad auth`) whose key is
  usable without a prompt (ssh-agent, or `RAD_PASSPHRASE`), and preferably a
  running node (`rad node start`). On Windows, Radicle runs under WSL, and
  the **Radicle** setting (`radicleCommand`) says how to run its tools: empty
  for WSL's default distribution on Windows and the PATH elsewhere, `native`,
  or `wsl -d <distribution>`. Under WSL, the service's paths are passed as
  `/mnt/<drive>/…`.

## What a playlist may hold

Playlists are shared: as git and Radicle repositories, and as federated links
that carry the whole playlist. So a playlist holds only references to works
and short metadata, never files (`playlist/PlaylistPolicy.h`, built on
`SPContentPolicy.h`):

- **Entries** are URIs that name a work. These are refused: local files and
  paths (`file:`, `C:\…`, `/home/…`), content embedded in the URI (`data:`,
  `blob:`), file-transfer protocols (`ftp:`, `sftp:`, `smb:`, …), direct links
  to audio, video or archive files, file-hosting services, and links to
  peer-to-peer file-sharing networks.
- **Metadata** (names, titles, artists, descriptions, revision messages) is
  plain text with a length limit. Text with control characters, long runs of
  encoded data, or peer-to-peer links is refused. A playlist holds at most
  10,000 entries.

`policy::checkChanges()` runs before the local, git and plugin services apply
a change, so a refused entry never gets in. The user sees the reason as the
change's error. What comes from elsewhere is sanitized as it is read: XSPF
from a repository, a federated link, or a plugin's playlist. Refused entries
are dropped and refused metadata is cleared. What goes out is sanitized
again: `xspf::write()` and `Upsl::embeddedUri()`. Playlists already in the
local database are left as they are, but their links share only what passes.

Local files dropped or pasted onto a playlist (from Local Files, or a
library track that has only a local key) become the `musik:` link that names
what they hold ([RFC-0002](../specs/rfc-0002-musik-uri-scheme.md)). The
translation is `app::playlists::entriesForRefs()`, and the details come from
the library, or from the file's tags when it isn't imported:

| Known | Link |
|-------|------|
| a valid ISRC | `musik:isrc:GBAYE0601498` |
| artist and album | `musik:artist:Radiohead:release:OK%20Computer:track:6:name:Karma%20Police` |
| less | `musik:track?name=Xtal&artist_name=Aphex%20Twin` |

The entry also carries the title, artist and duration, so it shows before it
resolves. It still plays from your file, because the local service finds
library tracks by title and artist.

Peer-to-peer file-sharing links are also refused wherever they come into the
client. These are BitTorrent (`magnet:`, `.torrent` files, info hashes),
eDonkey (`ed2k:`), Direct Connect (`dchub:`, `adc:`), Gnutella, the Thunder,
FlashGet and QQ download links, Kazaa (`sig2dat:`) and Usenet `.nzb` files.
The check covers text pasted into tables and text fields, navigation (the
address bar, search and links), and URLs opened in the system browser. Links
are found anywhere in the text, percent-encoded or not. The refusal is shown
in the info bar.

## In the client

`app::registerPlaylistServices` registers the local service, then (in a build
with `BUNGALOW_ENABLE_GIT`, on by default) the git, GitHub and Radicle services, before
plugins load. `app/playlist/PlaylistServices.h` has the actions the sidebar and
the view share: `serviceFor`, `hostForNewPlaylists`, `playlistUriFor` (a
playlist URI, or a git URL pasted into **New playlist**, which subscribes to
it), and `syncLater`, which syncs on the playlist thread and fires
`RootlistEvents` when something changed.

- **The sidebar** (`PlaylistConcept`): **New playlist** creates a playlist on
  the playlist host (on the playlist thread when the host is versioned), or
  subscribes when given a URL or a Radicle id. Renaming renames the node
  and, when the user may, the playlist itself. Every rootlist playlist is
  synced when the app starts. Dropping tracks on a playlist the user may
  change adds them at the end.
- **The view** (`PlaylistView`): it shows the playlist from its service and
  pulls it on every visit. Drops, deletions (with undo) and reordering go
  through the service, then sync. The **…** menu offers adding to or removing
  from the sidebar, **Fork**, **Propose changes**, **Fetch changes** and
  **History**.

## Writing a playlist service

In C++, derive from `service::PlaylistService` and register the service, or
implement `IPlaylistService` in a plugin. In Python, override
`match_playlist()` and the other playlist methods of `bungalow.Service`. See
[Plugins](./plugins.md#playlists). A service that keeps its own history
only has to implement `getHead`, `getRevisions` and `getSnapshot` to get the
history view. `bungalow/examples/plugin/playlists/sample_playlists.py` is a
complete event-sourced service in about 150 lines.

Tests: `bungalow-playlist-test` (the model, XSPF, URIs),
`bungalow-rootlist-test` (the local service and rootlist),
`bungalow-git-playlist-test` (the git service against folder repositories: two
users, two devices, merges, forks, history), `bungalow-radicle-playlist-test`
(the Radicle service against a stand-in network: `rad` simulated, `git` real)
and `bungalow-python-plugin-test`
(the sample Python service through the plugin boundary).

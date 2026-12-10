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
the playlist worker thread (`AppContext::playlistExecutor()`). A service
called from both threads guards its own state.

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

| Hook | Generic git | `GitHubPlaylistService` |
|------|-------------|-------------------------|
| `matchRemote` | 1 for any repository | 10 for github.com |
| `ownsRemote` | under the playlist host | that, or owned by the signed-in GitHub user |
| `credentialsFor` | the HTTPS sign-in for the host | the GitHub token |
| `createRemoteRepository` | `git init --bare` for a folder; otherwise left to the push | `POST /user/repos` (or the organisation's) |
| `forkRemoteRepository` | a repository named after the source, next to the playlist host | `POST /repos/{owner}/{repo}/forks` |
| `openMergeRequest` | an error that names the fork to pull from | `POST /repos/{owner}/{repo}/pulls`, returning the pull request's URL |

Supporting GitLab or Gitea means writing one more subclass and registering it
in `app::registerPlaylistServices`.

## In the client

`app::registerPlaylistServices` registers the local service, then (in a build
with `BUNGALOW_ENABLE_GIT`, on by default) the git and GitHub services, before
plugins load. `app/playlist/PlaylistServices.h` has the actions the sidebar and
the view share: `serviceFor`, `hostForNewPlaylists`, `playlistUriFor` (a
playlist URI, or a git URL pasted into **New playlist**, which subscribes to
it), and `syncLater`, which syncs on the playlist thread and fires
`RootlistEvents` when something changed.

- **The sidebar** (`PlaylistConcept`): **New playlist** creates a playlist on
  the playlist host, or subscribes when given a URL. Renaming renames the node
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
users, two devices, merges, forks, history) and `bungalow-python-plugin-test`
(the sample Python service through the plugin boundary).

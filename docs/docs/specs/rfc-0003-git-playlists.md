---
title: "RFC-0003: Playlists in git repositories"
sidebar_label: "RFC-0003: Git playlists"
sidebar_position: 4
slug: /specs/rfc-0003
---

# RFC-0003: Playlists in git repositories

| | |
|---|---|
| **Status** | **Draft** |
| **Created** | 2026-12-10 |
| **Author(s)** | Alexander Forselius (@drsounds) |
| **Scope** | How a playlist is laid out in a git repository, and the URI that names it. Like RFC-0001, this is a wire format. It doesn't prescribe how a client syncs, shows or merges playlists, but §6 gives the behaviour Bungalow uses so that clients agree. |

## 1. Abstract

A playlist can be hosted in a **git repository**, one playlist per
repository. The playlist is an XSPF file at the repository root, and every
change to it is a commit. Since anyone can host a git repository (on GitHub,
GitLab, a self-hosted server or a shared folder), this is a decentralized way
to publish, subscribe to, fork and propose changes to playlists. It needs no
playlist-specific server, and every playlist has a full history.

## 2. Terminology

The key words **MUST**, **SHOULD** and **MAY** are as in RFC 2119. A
*content reference* is a URI that names a piece of music, preferably a
`musik:` URI ([RFC-0002](./rfc-0002-musik-uri-scheme.md)).

## 3. The URI

```
musik:playlist:git:<base62(repository-url)>
```

- `repository-url` is the URL a git client clones the repository from:
  `https://…`, `http://…`, `ssh://…`, `git://…`, `file://…`, the scp-like
  form `user@host:path`, a local path, or a URL a git remote helper takes,
  such as Radicle's `rad://<RID>[/<NID>]` (§5.1).
- Writers **SHOULD** write a Radicle repository id as `rad://<RID>`, not as
  `rad:<RID>`, which readers **MAY** also accept.
- It is encoded with the Base62 alphabet and byte encoding of RFC-0001 §4.1,
  so the URI holds no characters that clash with URI delimiters.
- Readers **SHOULD** accept the prefixes `bungalow:playlist:git:`,
  `space:playlist:git:`, `spotify:playlist:git:` and `spacify:playlist:git:`
  as equivalent, and **SHOULD** write `musik:`.
- Two URIs name the same playlist when their URLs name the same repository.
  Readers **SHOULD** treat URLs as the same repository when they differ only
  in the user, the case of the host, or a trailing `.git`. The same
  repository reached over HTTPS and over SSH has two URIs. Publishers
  **SHOULD** share the HTTPS one, which anyone can read.

The URI names the repository, not a revision. It always means the playlist as
the repository's default branch has it now.

## 4. The repository

### 4.1 Layout

- The playlist is the file `playlist.xspf` at the root of the default branch
  (`main` when the repository is created for a playlist).
- The repository **MAY** hold other files (a README, a cover image). Clients
  **MUST** keep them when they commit a change.

### 4.2 `playlist.xspf`

The file is an [XSPF](https://xspf.org/xspf-v1.html) version 1 document in
UTF-8:

| XSPF element | Meaning |
|--------------|---------|
| `playlist/title` | the playlist's name |
| `playlist/creator` | its owner, e.g. a federated handle `@alice@example.social` |
| `playlist/annotation` | its description |
| `playlist/trackList/track` | one item, in order |
| `track/location` | the item's content reference, **REQUIRED** |
| `track/title`, `track/creator`, `track/duration` | what is known about it for display (duration in milliseconds) |

- `location` holds the content reference as it is: `musik:isrc:…`,
  `musik:artist:…:track:…`, or another URI the client understands. It isn't
  required to be a URL that can be fetched.
- Readers **MUST** ignore elements and extensions they don't understand, and
  **SHOULD** skip a track without a `location`.
- Writers **SHOULD** write only what they know, so that a diff shows real
  changes.

```xml
<?xml version="1.0" encoding="UTF-8"?>
<playlist version="1" xmlns="http://xspf.org/ns/0/">
  <title>Road Trip</title>
  <creator>@alice@example.social</creator>
  <trackList>
    <track><location>musik:isrc:GBAYE0601498</location><title>Jynweythek</title></track>
    <track><location>musik:isrc:USSM19900001</location></track>
  </trackList>
</playlist>
```

### 4.3 Commits

Each change is a commit on the default branch. The **author** is the person
who made the change, and the author time is when they made it. A client that
receives changes made elsewhere **SHOULD** commit them with their original
author and time. The commit message **SHOULD** describe the change ("Add 2
items, remove 1 item").

The history is the playlist's revision log. A revision's changes are the
difference between its playlist and its first parent's.

## 5. Ownership, subscribing and forking

- **Owning**: the user's playlists live under a base they choose (for example
  `git@github.com:alice` or `https://git.example.org/alice`), one repository
  per playlist, `<base>/<name>.git`. Whoever can push to a repository owns
  its playlist.
- **Subscribing** is cloning: a client opens any playlist it can read, and
  pulls it again to update it.
- **Forking** copies the repository, with its history, to one the user owns.
  The fork **SHOULD** remember the repository it came from.
- **Proposing changes**: a fork's changes are offered back as the host's
  merge request (a GitHub pull request, for example). On a host without
  them, the owner of the original pulls from the fork.

Authentication is git's own: SSH keys, or HTTPS credentials or tokens. A
public repository needs none to be read.

### 5.1 Radicle

On [Radicle](https://radicle.xyz), a peer-to-peer network for git, there is
no host. A repository is named by its id, `rad:z…`, and reached through
Radicle's git remote helper as `rad://<RID>`. The terms of this section map
onto Radicle as follows:

| | Radicle |
|---|---|
| owning | being a delegate of the repository; its creator is one (`rad init`) |
| the playlist | the canonical default branch, `rad://<RID>`, which the delegates agree on |
| a fork | the user's namespace in the same repository, `rad://<RID>/<NID>` |
| proposing changes | a Radicle patch from the fork's branch |

Every peer's namespace is a playlist URI of its own, so a client can open
anyone's copy. Commits are signed by Radicle with the peer's key.

## 6. Merging (informative)

When a playlist has changed both locally and in the repository, Bungalow
merges the two without conflicts:

1. Take the merge base's playlist, ours and theirs.
2. Diff base to ours as a list of item changes: insertions, and removals
   that name the items they remove.
3. Replay them onto theirs. An insertion lands after the item it was
   inserted after, wherever that item is now. A removal removes the item it
   names, wherever it is now, and does nothing when the item is already gone.
   A rename or description change from our side is applied on top of theirs,
   so the side that merges last wins.
4. Commit the result with both tips as parents, and push.

A client that merges another way still produces a valid repository. Commits
are ordinary git commits.

## 7. Security considerations

- A playlist is data. Clients **MUST NOT** run anything from the repository,
  and **MUST** treat `location` values as references to look up, never as
  commands or local paths to open.
- Clients **SHOULD** verify SSH host keys (`known_hosts`) and HTTPS
  certificates as git does, and store credentials only in encrypted form.
- Removing a subscription from a client **MUST NOT** delete the repository.
- Anyone who can push to the repository can change the playlist. The history
  shows who did.

## 8. Implementation status

| | C++ client |
|---|---|
| URI, aliases | ✅ `playlist::GitPlaylistUri` |
| XSPF profile | ✅ `playlist::xspf` |
| Hosting, subscribing, sync, merge, history | ✅ `playlist::GitPlaylistService` (libgit2: HTTPS, SSH, folders) |
| Forks and pull requests | ✅ GitHub (`GitHubPlaylistService`). Other hosts: forks; merge requests are left to the owner |
| Radicle (§5.1) | ✅ `playlist::RadiclePlaylistService`, through Radicle's `rad` and `git` tools |

See [Playlists](../architecture/playlists.md).

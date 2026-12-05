---
title: Data and the library
sidebar_position: 7
---

# Data and the library

The library is a local **SQLite** database owned by the user. Content is
described with standard identifiers rather than vendor row ids:

| Entity | Key |
|--------|-----|
| Artist | ISNI |
| Recording | ISRC |
| Release | UPC |

## Where the database lives

`BungalowApp` opens `resources/bungalow.db` next to the executable if it exists.
Otherwise it creates `bungalow.db` in the user data directory
(`%APPDATA%\Bungalow` on Windows). The `Database` class
(`bungalow/include/Database.h`) creates any missing tables on open and migrates
older schemas.

## Schema

| Table | Holds |
|-------|-------|
| `artists` | `isni` (primary key), `name` |
| `recordings` | recordings keyed by ISRC, with name and version |
| `recording_artists` | recording ↔ artist links |
| `labels` | record labels |
| `releases` | releases keyed by UPC, with release date and label |
| `release_artists` | release ↔ artist links, with `is_primary` |
| `tracks` | a recording's position on a release |
| `saves` | what the user saved to their library (soft-deleted with `deleted_at`) |
| `files`, `audio_files`, `track_audio_files` | local files, their audio metadata and cover art, and which track they are |
| `compositions`, `melodies`, `lyrics`, `works`, `projects` | named music-production entities |
| `composition_files`, `melody_files`, `lyrics_files`, `project_files` | production entities' links to `files` |
| `project_compositions`, `project_melodies`, `project_lyrics`, `project_works` | project membership |
| `playables`, `playable_tracks` | playable URIs and the tracks they play |
| `downloads` | the download manager's queue and history |
| `bookmarks` | hierarchical site and app bookmarks (see [Sites and bookmarks](../apps/sites-and-bookmarks.md)) |
| `accepted_domains` | hosts the user allowed web content to load from |
| `db_tables` | definitions of user tables |
| `user_<name>` | one table per user-defined table |

The `SP*` classes in `bungalow/include/models` (`SPArtist`, `SPRecording`,
`SPRelease`, `SPLabel`, `SPTrack`, `SPAudioFile`, `SPPlayable`, …) are the
object models for these tables.

A release carries its record label through `releases.label_id`; tracks show
the label of their release. The library's sidebar has a **Labels** browse page
(`bungalow:library:labels`) with a per-label detail page, and the Releases and
All Tracks tables have a Label column.

## Importing local files

`LocalFilesView` (`bungalow:localfiles`) lists local audio files.

Every import path (scanning a folder, adding files, completed downloads) goes
through `AudioImporter`. It reads the embedded tags (ID3v1/v2, FLAC and Ogg
Vorbis comments, MP4 atoms) and fills `files`, `audio_files` and `playables`.
Then it breaks the file out into the content tables:

| Tag | Becomes |
|-----|---------|
| Title (minus a `(Version)` or `(feat. X)` suffix) and version | a `recordings` row, keyed by the ISRC tag |
| Artist, split on `;` and feat./ft. | `artists` and `recording_artists` credits, the first one primary |
| Album, album artist and year | a `releases` row with a `release_artists` credit |
| Label (TPUB / LABEL / PUBLISHER) | the release's `labels` row, linked through `releases.label_id` |
| Track number | `tracks.number` on the recording's track on that release |

The track is linked to the file (`track_audio_files`, `playable_tracks`) and
saved to the library, so it can be played as `bungalow:track:<id>`.

Identifiers missing from the tags become `local:` keys built from the names,
so importing the same file again matches the existing rows instead of
duplicating them. A file without tags is named from "Artist - Title" in its
filename. `MusicScanner` first offers such files to MusicBrainz, which can
identify them online.

## Music production

The **Music > Production** sidebar contains Projects, Compositions, Melodies,
Lyrics and Works. Use **+** to create a named item; double-click or
right-click a row to edit it, manage its links or delete it. In **Manage
Projects** (or a project's **Manage Project Items**), select entries to
toggle their membership. An item can belong to any number of projects.

**Manage Files** selects existing local files and reuses their `files` rows.
Compositions and melodies accept `.mid`, lyrics accept `.txt`, and projects
accept `.flp`, `.lmms` and `.zip`; each may have multiple files. Works do not
have file attachments. Unlinking or deleting an item never deletes the file or
other entities. Production files do not appear in the audio-only Local Files
view unless separately imported as audio.

## User tables

`DatabaseFeature` adds a small database manager to the client:

* `bungalow:database` opens the **table manager**, where you create tables
  with typed columns.
* Each table appears under the `DATABASE` section of the sidebar and opens at
  `bungalow:table:<name>`.
* Each row opens at `bungalow:table:<name>:<id>`. Row ids are UUIDs.

Table definitions are stored in `db_tables`, and the data in `user_<name>`
tables. Because the sidebar is rebuilt from `getSidebarNodes()`, new tables
appear in it right away.

## Entities in the UI

Views don't read the database directly when they show an entity by URI. They
go through the [URI store](../space/uri-store.md). At startup,
`registerEntityResolvers()` registers resolvers that turn entity URIs into
JSON from the library:

```
bungalow:artist:<isni>   {uri, type, isni, name}
bungalow:track:<id>      {uri, type, id, name, version, isrc, release, artists}
```

The store caches the JSON on disk, so a view shows the last known data straight
away and updates when the resolver returns.

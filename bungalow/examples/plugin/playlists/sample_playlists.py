"""A complete Bungalow playlist service plugin in Python.

Drop a file like this into <app>/Apps or ~/Bungalow: the playlists it hosts
open in the playlist view, can be added to the sidebar, and are changed
through it. It is loaded by PythonPluginTest.

The service is event sourced: a playlist is nothing but its revisions, and
the playlist as of any revision is its changes replayed from the start. That
is all a service needs to offer history, snapshots and taking revisions made
elsewhere. The store lives in memory, so the playlists last one run.
"""
import itertools
import time

import bungalow

ID = "se.bungalow.pysampleplaylists"
NAME = "Python Sample Playlists Plugin"
VERSION = "1.0.0"

PREFIX = "pysample:playlist:"


class SamplePlaylists(bungalow.Service):
    id = "pysample.playlists"
    name = "Python Sample Playlists"

    def __init__(self):
        super().__init__()
        self._log = {}       # uri -> [Revision], oldest first
        self._owner = {}     # uri -> whether it is the user's
        self._upstream = {}  # fork uri -> the uri it was forked from
        self._ids = itertools.count(1)

    # -- Hosting ---------------------------------------------------------------
    def match_playlist(self, uri):
        return 5 if uri.startswith(PREFIX) else 0

    def playlists(self):
        return [self._replay(uri) for uri in self._log if self._owner[uri]]

    def playlist(self, uri):
        return self._replay(uri) if uri in self._log else None

    def permissions(self, uri):
        if uri not in self._log: return 0
        mine = bungalow.WRITE | bungalow.DELETE if self._owner[uri] else 0
        return bungalow.READ | bungalow.SHARE | bungalow.FORK | mine

    # -- Editing ---------------------------------------------------------------
    def create_playlist(self, name):
        uri = PREFIX + str(next(self._ids))
        self._log[uri] = []
        self._owner[uri] = True
        self._record(uri, [bungalow.Change.rename(name)], "Create playlist")
        return uri

    def delete_playlist(self, uri):
        self._known(uri)
        del self._log[uri], self._owner[uri]
        self._upstream.pop(uri, None)

    def apply_changes(self, uri, changes, message):
        self._known(uri)
        if not self._owner[uri]:
            raise PermissionError("This playlist isn't yours to change.")
        # All or nothing: try them on the playlist first.
        playlist = self._replay(uri)
        for change in changes:
            change.apply(playlist)
        return self._record(uri, changes, message)

    # -- Revisions -------------------------------------------------------------
    def head(self, uri):
        self._known(uri)
        return self._log[uri][-1].id if self._log[uri] else ""

    def revisions(self, uri, since, limit):
        self._known(uri)
        newest_first = list(reversed(self._log[uri]))
        out = []
        for revision in newest_first:
            if revision.id == since or len(out) >= limit: break
            out.append(revision)
        return out

    def snapshot(self, uri, revision):
        self._known(uri)
        ids = [r.id for r in self._log[uri]]
        if revision not in ids: return None
        return self._replay(uri, upto=ids.index(revision) + 1)

    def receive_revisions(self, uri, revisions):
        self._known(uri)
        for revision in revisions:
            playlist = self._replay(uri)
            for change in revision.changes:
                change.apply(playlist)  # raises when it doesn't fit: nothing more is taken
            self._record(uri, revision.changes, revision.message, revision.author, revision.timestamp)
        return self.head(uri)

    def sync(self, uri):
        self._known(uri)
        return False  # nowhere else to exchange revisions with

    # -- Sharing ---------------------------------------------------------------
    def fork(self, uri):
        self._known(uri)
        copy = PREFIX + str(next(self._ids))
        self._log[copy] = list(self._log[uri])
        self._owner[copy] = True
        self._upstream[copy] = uri
        return copy

    def request_merge(self, uri, title, body):
        self._known(uri)
        upstream = self._upstream.get(uri)
        if upstream is None:
            raise ValueError("This playlist isn't a fork of another one.")
        # A real host opens a request for its owner; this one takes them at once.
        theirs = {r.id for r in self._log[upstream]}
        self._log[upstream].extend(r for r in self._log[uri] if r.id not in theirs)
        return "https://example.invalid/merge/" + uri[len(PREFIX):]

    # -- The store -------------------------------------------------------------
    def _known(self, uri):
        if uri not in self._log:
            raise KeyError("No such playlist: " + uri)

    def _replay(self, uri, upto=None):
        log = self._log[uri][:upto]
        playlist = bungalow.Playlist(uri=uri, owner="me" if self._owner[uri] else "someone",
                                     revision=log[-1].id if log else "")
        for revision in log:
            for change in revision.changes:
                change.apply(playlist)
        return playlist

    def _record(self, uri, changes, message, author="me", timestamp=None):
        log = self._log[uri]
        revision = bungalow.Revision(
            id="%s@%d" % (uri[len(PREFIX):], next(self._ids)), changes=list(changes),
            parents=[log[-1].id] if log else [], author=author or "me",
            timestamp=timestamp or int(time.time()), message=message or "")
        log.append(revision)
        return revision.id


def activate(context):
    context.register_service(SamplePlaylists())

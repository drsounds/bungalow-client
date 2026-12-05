"""A complete Bungalow music catalogue plugin in Python.

Drop a file like this into <app>/Apps or ~/Bungalow: it gets its own pages
under CATALOGS and its hits in the search view, beside MusicBrainz. It is the
Python twin of SampleCatalogue.cpp, and is loaded by PythonPluginTest.

The catalogue is a stand-in holding one artist, release and recording.
Searching for "offline" shows how a failure is reported.
"""
import bungalow

ID = "se.bungalow.pysamplecatalogue"
NAME = "Python Sample Catalogue Plugin"
VERSION = "1.0.0"

ARTIST = bungalow.Artist("a1", "Python Artist")
RELEASE = bungalow.Release("r1", "Python Album", artist=ARTIST.name, release_date="1991")
RECORDING = bungalow.Recording("t1", "Python Song", isrc="PYSAMPLE00001", duration_ms=180000,
                               artists=[ARTIST.name, "Guest"])


class SampleCatalogue(bungalow.Service):
    id = "pysample.catalogue"
    name = "Python Sample Catalogue"

    # Catalogue methods run on a background thread, so they may block on the
    # network. Override only what the catalogue can do.
    def search_artists(self, query):
        if query == "offline":
            raise ConnectionError("The Python catalogue is offline")
        return [ARTIST]

    def search_recordings(self, query):
        return [RECORDING]

    def recording_by_isrc(self, isrc):
        return RECORDING if isrc == RECORDING.isrc else None

    def releases_by_artist(self, artist_id, offset, limit):
        return [RELEASE][offset:offset + limit] if artist_id == ARTIST.id else []

    def recordings_by_release(self, release_id, offset, limit):
        return [RECORDING][offset:offset + limit] if release_id == RELEASE.id else []


def activate(context):
    context.register_service(SampleCatalogue())

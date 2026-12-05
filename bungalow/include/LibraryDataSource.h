#pragma once

#include "PlayQueueEntry.h"
#include "SPTableDataSource.h"

#include <sqlite3.h>
#include <string>
#include <vector>

namespace space {

struct LibraryRow {
    std::string name;        // recording name
    std::string artists;     // comma-joined recording artist names
    std::string releaseName; // release name
    std::string labelName;   // the release's label name, "" without one
    std::string artistsMarkup; // the artists as links to their pages (SPRichText markup), "" without any
    std::string releaseMarkup; // the release as a link to its page, "" without one
    int         trackId  = 0;
    bool        playable = false; // true if at least one playable_tracks entry exists
};

/**
 * LibraryDataSource
 *
 * Queries the 'saves' table (non-deleted) and joins through:
 *   saves → tracks → recordings → releases → labels
 *   recordings → recording_artists → artists   (for the Artists column)
 *
 * Columns exposed: Name | Artists | Release | Label
 */
class LibraryDataSource : public SPTableDataSource {
public:
    explicit LibraryDataSource(sqlite3* db);
    ~LibraryDataSource() override = default;

    int         getColumnCount()                    override { return 4; }
    int         getRowCount()                       override;
    std::string getTextForCell(int column, int row) override;
    std::string getMarkupForCell(int column, int row) override;
    std::string getTextForColumn(int column)        override;
    int         getTrackIdForRow(int row)           override;
    bool        isRowPlayable(int row)              override;
    std::string getRowUri(int index)                override;

    /** Reload rows from the database (call after saves change). */
    void reload(sqlite3* db);

    /**
     * Build a PlayQueueEntry for every row in the current snapshot.
     * Resolves all track→URI mappings with a single SQL query.
     * Rows without a playable_tracks entry have playable=false and empty uri.
     */
    std::vector<PlayQueueEntry> buildQueueEntries(sqlite3* db) const;

private:
    std::vector<LibraryRow> m_rows;

    void load(sqlite3* db);
};

} // namespace space

#ifndef TABLEVIEWDATASOURCE_H
#define TABLEVIEWDATASOURCE_H
#include <map>
#include <string>
#include <vector>
using namespace std;

namespace space {
class SPTableCell;
class SPTableDataSource
{
    public:

        SPTableDataSource();
        virtual ~SPTableDataSource();
        virtual int getColumnCount() { return 0; }
        virtual int getRowCount() { return 0; }
        virtual string getUriForCell (int column, int row) { return ""; }
        virtual string getTextForCell (int column, int row) { return ""; }
        /// The cell as markup (see SPRichText), for cells with links, images
        /// or formatting: e.g. one <link uri="…"> per artist.  "" for a cell
        /// of plain text, which is the default.  Text from data must be
        /// escaped; SPRichText::link() and escape() do that.
        virtual string getMarkupForCell (int /*column*/, int /*row*/) { return ""; }
        virtual string getTextForColumn (int column) { return ""; }
        virtual string getRowUri(int index) { return ""; }
        virtual bool isRowActive(int index) { return false; }
        virtual bool isCellActive (int index) { return false; }
        virtual void *getDataForCell(int index) { return NULL; }
        virtual bool compareTableCells(int column, SPTableCell *t1, SPTableCell *t2) { return false; }

        /// Returns an application-defined integer identifier for the given row
        /// (e.g. a database track ID).  Returns 0 if not applicable.
        virtual int getTrackIdForRow(int /*row*/) { return 0; }

        /// Returns a progress value in [0, 1] for the given row, or -1 if no
        /// progress bar should be drawn.  When >= 0 the last column of that row
        /// renders a filled progress bar instead of text.
        virtual float getProgressForRow(int /*row*/) { return -1.f; }

        /// Returns false if the row's track cannot be played (no playable URI
        /// is associated with it).  The table uses a muted color for such rows.
        virtual bool isRowPlayable(int /*row*/) { return true; }

        /// The URIs to drag for the given rows, in that order.  Empty when the
        /// rows cannot be dragged, which is the default.
        virtual vector<string> getDragUris(const vector<int>& /*rows*/) { return vector<string>(); }

        /// One line of the expanded area under a row (see isRowExpandable).
        struct Detail {
            string text;      ///< what the line says
            string icon;      ///< image to show before the text, "" for none
            string uri;       ///< what the line stands for, "" for none
            string service;   ///< the service the line is a version on, "" for none
            string trailing;  ///< text drawn at the right end of the line, e.g. the source's name
            bool   missing = false; ///< drawn in red: something that should be here is not
        };

        /// How a row is drawn when it isn't an ordinary line of cells. The default is
        /// a striped line of the standard height.
        struct RowLook {
            enum Kind {
                Line,      ///< cells in columns
                Heading,   ///< a block's heading: title, label, and the block's picture
                Spacer     ///< empty space, e.g. to let a block's picture end before the next one
            };
            Kind   kind = Line;
            int    height = 0;        ///< pixels; 0 for the standard height
            string title;             ///< Heading: the big text
            string titleUri;          ///< Heading: what the title links to, "" for plain text
            string label;             ///< Heading: text at the right end, e.g. the source
            string image;             ///< Heading: the picture shown in the inset at the left
            bool   striped = true;    ///< Line: gets the skin's row background
            int    stripeIndex = -1;  ///< Line: position within its block, for the stripe colour; -1 uses the row number
            bool   missing = false;   ///< Line: drawn in red
            bool   dimFirst = false;  ///< Line: the first column (a number) is drawn faintly
            bool   wrapBand = false;  ///< Line: when open, its area also holds the line itself
            bool   rule = false;      ///< Spacer: a thin line across the table, between blocks
        };
        virtual RowLook getRowLook(int /*row*/) { return RowLook(); }
        /// A data source that changes which rows it has (blocks opening and closing, results
        /// arriving) says where the rows that remain went, so the table keeps its open and selected
        /// rows. Gives, for every old row that still exists, its new index; false when the rows
        /// are as they were. Asked by the table before it paints and when it opens or closes a row.
        virtual bool takeRowRemap(map<int, int>& /*remap*/) { return false; }
        /// Whether the column headings are drawn.
        virtual bool showsColumnHeader() { return true; }
        /// Width kept free at the left of the rows for the pictures of Heading rows.
        virtual int getImageInset() { return 0; }
        /// Whether the rows sit on a rounded card.
        virtual bool drawsCard() { return false; }
        /// How wide the column is, relative to the others.
        virtual int getColumnWeight(int /*column*/) { return 1; }

        /// Whether the table gives rows an expand/collapse arrow. Asked once
        /// per paint; rows that cannot expand just show no arrow.
        virtual bool supportsRowExpansion() { return false; }
        /// Whether the row has an expanded area to show.
        virtual bool isRowExpandable(int /*row*/) { return false; }
        /// The lines of the row's expanded area; only asked for open rows.
        virtual vector<Detail> getRowDetails(int /*row*/) { return vector<Detail>(); }
        /// Images drawn at the right end of the row, e.g. the services that can
        /// play it. Paths as SPGraphicsContext::loadImage() takes them.
        virtual vector<string> getRowBadges(int /*row*/) { return vector<string>(); }
        /// Called when the user opens a row, before its details are asked for,
        /// so the source can start collecting them.
        virtual void rowExpanded(int /*row*/) {}
        /// Called when the user closes a row's area.
        virtual void rowCollapsed(int /*row*/) {}

        virtual vector<int> getSelectedIndexes() { return vector<int>(); }
        virtual bool isIndexSelected (int index) { return false; }
        virtual void addIndexesToSelection(int index) {}
        virtual void removeIndexesFromSelection (int index) {}

    protected:
    private:
};
}
#endif // TABLEVIEWDATASOURCE_H

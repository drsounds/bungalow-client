#ifndef TABLEVIEWELEMENT_H
#define TABLEVIEWELEMENT_H
#include "SPElement.h"
#include "SPDragDrop.h"
#include "SPTableCell.h"
#include "SPTableDataSource.h"
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace std;

namespace space {
class SPTableDataSource;
class SPKeyEventArgs;
class SPTableRow;
class SPTableColumnHeader;
class SPImage;
/**
 * A table of rows from a data source.
 *
 * Drag and drop: pressing a row and moving the pointer drags the selected
 * rows, as the URIs the data source gives for them (getDragUris). The table
 * is also a drop target once setDropHandler() says which drags it takes; it
 * then shows the insertion line and hands the drop over with its row index.
 *
 * Links: a cell the data source gives markup for (getMarkupForCell) is drawn
 * as rich text. Its links show a hand cursor and an underline under the
 * pointer, and a click on one navigates to it instead of selecting the row.
 *
 * Selection: click selects a row; Shift+click extends the selection from the
 * anchor row to the clicked one; Ctrl (Cmd on macOS)+click picks single rows
 * in or out. Up/Down move the selection; Shift+Up/Down grow or shrink the
 * range from the anchor; Ctrl+Up/Down move the cursor without selecting, and
 * Ctrl+Space picks the cursor row; Ctrl+A selects everything. Only the table
 * last clicked takes keys (see keyTarget).
 *
 * Expansion: a data source that supportsRowExpansion() gives its expandable
 * rows an arrow (ic_expand.png / ic_expanded.png) in front of the first
 * column. Clicking it opens an area under the row, on a darker background
 * with a rounded border, holding the lines getRowDetails() gives. Rows may
 * therefore differ in height; use rowAtY() and rowTop(), not a fixed height.
 *
 * Double-clicking a line of the expanded area dispatches "rowdetaildblclicked"
 * (SPTableRowEventArgs with getDetail()) instead of "rowdblclicked".
 *
 * Clipboard: Ctrl+C (Cmd+C) copies the selected rows' drag URIs to the
 * clipboard of the graphics context (SPDataTransfer, as text one URI per
 * line); Ctrl+X also removes the rows, when the table can delete; Ctrl+V
 * pastes the URIs after the last selected row (or at the end) through the
 * drop handler, so a table takes a paste when it takes a drop.
 *
 * Delete: a table with a delete handler (setDeleteHandler) removes the
 * selected rows on Delete (Backspace on macOS), after the confirm callback
 * agrees. Every removal that gives back an undo is kept in a history, and
 * Ctrl+Z (Cmd+Z on macOS) takes the latest back.
 */
class SPTableElement : public SPElement, public SPDropTarget
{
    public:
        /// Whether the table takes a drag.
        using DropFilter  = std::function<bool(const SPDragData&)>;
        /// Takes a drop in front of row index; returns whether it was taken.
        using DropHandler = std::function<bool(const SPDragData&, int index)>;
        void setDropHandler(DropFilter accepts, DropHandler drop) {
            m_dropFilter  = std::move(accepts);
            m_dropHandler = std::move(drop);
        }

        /// Removes the rows (ascending). Returns what takes the removal back,
        /// or an empty function when nothing was removed. The remover refreshes
        /// the table's data itself, and so must the undo.
        using RemoveRows  = std::function<std::function<void()>(const std::vector<int>& rows)>;
        /// Whether the user agrees to removing the rows.
        using ConfirmRows = std::function<bool(const std::vector<int>& rows)>;
        /// Makes the table's rows deletable. Without @p confirm rows go at once.
        void setDeleteHandler(RemoveRows remove, ConfirmRows confirm = nullptr) {
            m_remove  = std::move(remove);
            m_confirm = std::move(confirm);
        }
        bool canDelete() const { return static_cast<bool>(m_remove); }
        /// Deletes the selected rows (after confirming); true when they went.
        bool deleteSelectedRows();
        /// Takes the latest deletion back; false when there is none.
        bool undo();
        bool canUndo() const { return !m_history.empty(); }
        void clearUndoHistory() { m_history.clear(); }
        void selectAll();

        /// Copies the selected rows' URIs to the clipboard; false when there are none.
        bool copySelectedRows();
        /// Copies the selected rows, then deletes them; false when nothing went.
        bool cutSelectedRows();
        /// Whether the table would take a paste of what the clipboard holds.
        bool canPaste();
        /// Pastes the clipboard's URIs after the last selected row, or at the
        /// end; true when they were taken.
        bool pasteFromClipboard();

        /// The table keys go to: the one last clicked, while it is on screen.
        static SPTableElement *keyTarget() { return s_keyTarget; }

        SPTableDataSource *dataSource;
        /** When true, zebra stripes continue past the last data row to fill
         *  the parent view's remaining height (iTunes-style empty-area fill). */
        bool fullView = false;
        bool gradientView = false;
        /** When true the table is as tall as its rows (not the space it is given), so the
         *  element holding it scrolls when the rows run past its bottom. */
        bool autoHeight = false;

        bool isRowSelected(int row) const { return m_selectedRows.count(row) > 0; }
        vector<int> getSelectedRows() const {
            return vector<int>(m_selectedRows.begin(), m_selectedRows.end());
        }
        /** Replaces the selection; the last row becomes the keyboard anchor. */
        void setSelectedRows(const vector<int>& rows) {
            m_selectedRows = std::set<int>(rows.begin(), rows.end());
            m_anchorRow = m_cursorRow = rows.empty() ? -1 : rows.back();
            m_showCursor = false;
            invalidate();
        }
        /// The row whose line or expanded area is at the window y, or -1.
        int rowAtY(int absoluteY) const;
        /// Whether the row's expanded area is open.
        bool isRowExpanded(int row) const { return m_expanded.count(row) > 0; }
        /// Opens or closes the row's expanded area, if it has one.
        void setRowExpanded(int row, bool expanded);
        /// The y of the row's top below the first row's top, in pixels.
        int rowTop(int row) const;
        int dropIndexAtY(int absoluteY) const;
        void setDropIndex(int index) {
            if (m_dropIndex == index) return;
            m_dropIndex = index;
            invalidate();
        }

        SPTableElement();
        SPTableElement(SPElement *parent, SPTableDataSource *dataSource);
        vector<SPTableRow *> rows;
        vector<SPTableColumnHeader *> columns;
        virtual ~SPTableElement();
        virtual string getType() override;
        virtual void paint(int x, int y, SPGraphicsContext *g) override;
        virtual void scroll(int scrollX, int scrollY, int x, int y) override;
        virtual void mouseDown(SPObject* sender, SPEventArgs* e) override;
        void mouseMove(SPObject* sender, SPEventArgs* e);
        void mouseUp(SPObject* sender, SPEventArgs* e);
        virtual void processEvent(const SPEvent& event);

        // SPDropTarget
        bool dragOver(int x, int y, const SPDragData& data) override;
        void dragLeave() override;
        bool drop(int x, int y, const SPDragData& data) override;

        /// The link under a point in window coordinates, or "".
        string linkAt(int x, int y) const;

    protected:
        void clearLinkHover() override;

    private:
        // The cells drawn as rich text in the last paint, by (row, column).
        using CellKey = std::pair<int, int>;
        std::map<CellKey, SPTableCell> m_cells;
        const SPTableCell *cellAt(int x, int y, CellKey *key = nullptr) const;
        int m_paintX = 0;        // window x of the first column (set during paint)
        CellKey m_hoverCell { -1, -1 };  // the cell whose link is under the pointer
        string m_pressedLink;    // the link the left button went down on
        CellKey m_pressedCell { -1, -1 };

        std::set<int> m_selectedRows;
        int m_anchorRow  = -1; // where a Shift range starts: the last row picked without Shift
        int m_cursorRow  = -1; // the row keys move: the other end of that range
        bool m_showCursor = false; // draw the cursor row (Ctrl+arrows move it apart from the selection)
        void selectRange(int from, int to);
        void pruneSelection();
        bool handleKey(const SPKeyEventArgs& key);
        bool isOnScreen();

        RemoveRows  m_remove;
        ConfirmRows m_confirm;
        struct Deletion {
            std::function<void()> undo;
            std::vector<int>      rows;
        };
        std::vector<Deletion> m_history;
        static constexpr size_t kMaxHistory = 100;
        static SPACE_DATA SPTableElement *s_keyTarget;
        int m_firstRowY  = 0;  // screen y of first data row (set during paint)
        std::set<int> m_expanded;  // rows whose area is open
        std::map<string, std::unique_ptr<SPImage>> m_icons; // by path; null when it failed to load
        SPImage *iconFor(SPGraphicsContext *g, const string& path);
        /// Height of the row's expanded area, 0 when closed.
        int detailHeight(int row) const;
        /// The height of the row's own line, and with its open area.
        int heightOf(int row) const;
        int rowSpan(int row) const;
        /// Rereads which rows have a height of their own (RowLook::height).
        void refreshHeights();
        bool fitHeight(); ///< sizes the table to its rows; true when that changed it
        /// Follows the data source's rows that moved (see SPTableDataSource::takeRowRemap).
        void applyRowRemap();
        std::map<int, int> m_heights;   // row -> height, for the rows that aren't kRowH tall
        std::vector<int> m_colLeft;     // each column's left edge from the first, and the right edge of the last
        void paintHeading(SPGraphicsContext *g, int row, const SPTableDataSource::RowLook& look,
                          int fullX, int x, int y, int width, int height, int inset, const SPColor& color);
        /// Row and whether the y is in its expanded area; row -1 when none.
        int locate(int absoluteY, bool *inDetail = nullptr) const;
        void paintDetails(SPGraphicsContext *g, int row, int x, int y, int width, const SPColor& color,
                          bool wrap, bool band, bool lines);
        static constexpr int kDetailLineH = 18;
        static constexpr int kDetailPad   = 4;
        static constexpr int kArrowSlot   = 20;  // width of the arrow before the first column
        static constexpr int kCardPad     = 8;   // space below the last row inside a card
        static constexpr int kCoverMargin = 8;   // space around a block's picture
        int m_dropIndex = -1;
        static constexpr int kRowH = 18;

        // A left press on a selected row, which becomes a drag once the
        // pointer has moved far enough.
        bool m_pressed = false;
        int  m_pressX  = 0;
        int  m_pressY  = 0;
        static constexpr int kDragThreshold = 4;
        void startDrag();

        DropFilter  m_dropFilter;
        DropHandler m_dropHandler;

        // Double-click detection
        using ClockType = std::chrono::steady_clock;
        ClockType::time_point m_lastClickTime {};
        int m_lastClickRow = -1;
        static constexpr int kDblClickMs = 300;
};
}
#endif // TABLEVIEWELEMENT_H

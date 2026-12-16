#include "SPTableElement.h"

#include "SPSkin.h"
#include "SPGraphicsContext.h"
#include "SPTableDataSource.h"
#include "SPMouseEventArgs.h"
#include "SPEventArgs.h"   // SPKeyEventArgs
#include "SPPlaybackEventArgs.h"  // SPTableRowEventArgs
#include "SPApplicationContext.h"
#include "Space.h"
#include "SPImage.h"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <utility>

namespace space {
    SPTableElement *SPTableElement::s_keyTarget = nullptr;

    SPTableElement::SPTableElement()
    {
        //ctor
    }
    void SPTableElement::scroll(int scrollX, int scrollY, int x, int y) {
        SPElement::scroll(scrollX, scrollY, x, y);
    }
    SPTableElement::SPTableElement(SPElement *parent, SPTableDataSource *dataSource)
    {
    	this->setTagName("table");
        //ctor
        this->dataSource = dataSource;
        this->addEventListener("mousedown", SPCallback(&SPTableElement::mouseDown), this, this);
        this->addEventListener("mousemove", SPCallback(&SPTableElement::mouseMove), this, this);
        this->addEventListener("mouseup", SPCallback(&SPTableElement::mouseUp), this, this);
        SPDragDrop::registerTarget(this, this);
    }
    SPTableElement::~SPTableElement()
    {
        SPDragDrop::unregisterTarget(this);
        if (s_keyTarget == this) s_keyTarget = nullptr;
        if (m_pressed && s_capturedElement == this) releaseMouseCapture();
    }
    string SPTableElement::getType() {
        return "table";
    }
    void SPTableElement::paint(int x, int y, SPGraphicsContext *g) {
        // Sized to the rows before anything is measured, and drawn in this same frame: a frame
        // left blank while the table is resized shows as a flicker whenever rows arrive.
        refreshHeights();
        if (autoHeight) fitHeight();
        std::vector<SPNode *> children = this->getChildNodes();
        x += this->getX() ;
        y += this->getY();
        this->absoluteBounds = {
	        x, y, this->getWidth(), this->getHeight()
        };

        int width =  this->getWidth();
        int height = this->getHeight();

        y = y + 1;
        SPTableDataSource *dataSource = this->dataSource;

        // Draw table data here
        width = this->getWidth();
        if (width < 1) {
            width = (this->getParentElement())->getWidth();
        }
        int columnY = y;
        // Draw column headers first (sticky at columnY)
        if (columnY < 60) {
            columnY = this->getParentElement()->getAbsoluteBounds().y + 1;
        }
        const bool isDark = (this->getColorScheme() == SP_COLOR_SCHEME_DARK);
        const bool showHeader = dataSource->showsColumnHeader();
        const int headerH = showHeader ? kRowH : 0;
        const int rowH = kRowH;

        // A card behind everything, for a view that groups its rows into blocks.
        if (dataSource->drawsCard()) {
            const int cardH = headerH + rowTop(dataSource->getRowCount()) + 2 * kCardPad;
            g->fillRoundedRectangle(x + 4, columnY, width - 8, cardH, 16,
                                    isDark ? SPColor(52, 56, 64, 255) : SPColor(221, 225, 232, 255));
        }

        // Pictures of the blocks go in an inset at the left; the rows use the rest.
        const int inset = std::max(0, dataSource->getImageInset());
        const int fullX = x;
        const int fullWidth = width;
        x += inset;
        width -= inset;

        int padding = 15;
        const int numCols = std::max(1, dataSource->getColumnCount());
        m_colLeft.assign(1, 0);
        int totalWeight = 0;
        for (int j = 0; j < numCols; j++) totalWeight += std::max(1, dataSource->getColumnWeight(j));
        int weightSoFar = 0;
        for (int j = 0; j < numCols; j++) {
            weightSoFar += std::max(1, dataSource->getColumnWeight(j));
            m_colLeft.push_back(width * weightSoFar / totalWeight);
        }
        const auto colLeft = [this](int j) { return m_colLeft[j]; };
        const auto colWidth = [this](int j) { return m_colLeft[j + 1] - m_colLeft[j]; };
        SPColor fgColor = this->getForegroundColor();

        m_firstRowY = columnY + headerH;  // remember for hit-testing in mouseDown
        m_paintX = x;
        if (showHeader) {
            this->getSkin()->drawTableHeader(g, this, x, columnY, width, rowH);
            for (int i = 0; i < dataSource->getColumnCount(); i++) {
                string text = dataSource->getTextForColumn(i);
                g->drawString(text, SPFontStyle("Tahoma", 11, 1, true, false), fgColor, x + padding + colLeft(i), columnY + 1, colWidth(i), rowH);
                g->drawString(text, SPFontStyle("Tahoma", 11, 1, false, false), fgColor.lighten(-10), x + padding + colLeft(i), columnY, colWidth(i), rowH);
            }
        }

        // Draw row backgrounds (zebra stripe) then row text
        int rowY = columnY + headerH;
        const bool expandable = dataSource->supportsRowExpansion();
        for (int i = 0; i < dataSource->getRowCount(); i++) {
            const SPTableDataSource::RowLook look = dataSource->getRowLook(i);
            if (look.kind != SPTableDataSource::RowLook::Line) continue;
            // Lines that aren't striped still show their selection.
            if (look.striped || isRowSelected(i))
                this->getSkin()->drawTableRow(g, this, look.stripeIndex >= 0 ? look.stripeIndex : i, x, rowY + rowTop(i), width, heightOf(i), i);
        }

        // Full-view mode: extend zebra stripes into the empty area below the last row
        if (this->fullView) {
            int parentBottom = this->getParentElement()->getAbsoluteBounds().y
                             + this->getParentElement()->getHeight();
            int emptyY   = rowY + rowTop(dataSource->getRowCount());
            int ghostRow = dataSource->getRowCount();
            if (gradientView) {
                // Let the skin fill the empty area; otherwise draw a gradient instead of zebra stripes
                const sp_rectangle empty { x, emptyY, width, parentBottom - emptyY, 0 };
                if (!this->getSkin()->drawElement(g, this, "", empty)) {
                    SPGradient gradient(
                        this->getBackgroundColor().lighten(0.5), this->getBackgroundColor().lighten(0),
                        0
                    );
                    g->fillRoundedLinearGradientRectangle(x, emptyY, width, parentBottom - emptyY, 0, 0, gradient);
                }
            } else {
                while (emptyY < parentBottom) {
                    this->getSkin()->drawTableRow(g, this, ghostRow, x, emptyY, width, rowH, ghostRow);
                    emptyY   += rowH;
                    ghostRow += 1;
                }
            }
        }

        rowY = columnY + headerH;
        const SPColor selFgColor(95, 132, 180, 255);
        const SPColor unplayableDark(163, 100, 105, 255);   // #e3c8d4
        const SPColor unplayableLight(105,   0,  46, 255);  // #69002e
        const SPColor missingColor(224, 64, 74, 255);
        for (int i = 0; i < dataSource->getRowCount(); i++) {
            const SPTableDataSource::RowLook look = dataSource->getRowLook(i);
            const int line = rowY;   // the row's own line; its expanded area follows
            const int lineH = heightOf(i);
            if (look.kind == SPTableDataSource::RowLook::Spacer) {
                if (look.rule)
                    // Darker than the background in both themes, with room below it before the next block.
                    g->fillRectangle(fullX, line + lineH - 22, fullWidth, 2, isDark ? SPColor(0, 0, 0, 90) : SPColor(0, 0, 0, 40));
                rowY += lineH;
                continue;
            }
            SPColor rowFg = fgColor;
            auto *app = SPApplicationContext::current();
            if (!dataSource->isRowPlayable(i)) {
                rowFg = isDark ? unplayableDark : unplayableLight;
            }
            if (app && app->hasCurrentPlayable()) {
                if (i < dataSource->getRowCount()) {
                    if (dataSource->getRowUri(i) == app->currentPlayableUri()) {
                        rowFg = SPColor(50, 255, 50, 255);
                    }
                }
            }
            if (isRowSelected(i)) {
                rowFg = selFgColor;
            }
            if (look.missing) rowFg = missingColor;

            const bool open = expandable && dataSource->isRowExpandable(i) && isRowExpanded(i);
            if (look.kind == SPTableDataSource::RowLook::Heading) {
                paintHeading(g, i, look, fullX, x, line, width, lineH, inset, rowFg);
                rowY += rowSpan(i);
                continue;
            }
            // A row that wraps its band sits inside it.
            if (open && look.wrapBand) paintDetails(g, i, x, line, width, rowFg, true, true, false);

            if (m_showCursor && s_keyTarget == this && i == m_cursorRow) {
                // Ctrl+arrows move the cursor apart from the selection: outline it.
                const SPColor cursorColor(99, 149, 234, 255);
                g->fillRectangle(x, rowY, width, 1, cursorColor);
                g->fillRectangle(x, rowY + rowH - 1, width, 1, cursorColor);
                g->fillRectangle(x, rowY, 1, rowH, cursorColor);
                g->fillRectangle(x + width - 1, rowY, 1, rowH, cursorColor);
            }
            float prog = dataSource->getProgressForRow(i);
            for (int j = 0; j < numCols; j++) {
                // Last column: draw a progress bar when progress >= 0
                if (prog >= 0.f && j == numCols - 1) {
                    int barX = x + colLeft(j) + padding;
                    int barW = colWidth(j) - padding * 2;
                    int barY = rowY + 4;
                    int barH = rowH - 8;
                    // Track background
                    if (!gradientView) {
                        g->fillRectangle(barX, barY, barW, barH, SPColor(80, 80, 80, 120));
                    }
                    // Filled portion
                    int filled = std::max(0, static_cast<int>(barW * prog));
                    if (filled > 0)
                        g->fillRectangle(barX, barY, filled, barH, SPColor(60, 120, 220, 220));
                } else {
                    const int left = x + colLeft(j) + padding + (j == 0 && expandable ? kArrowSlot - padding : 0);
                    const SPFontStyle cellFont("Tahoma", 11, 1, false, false);
                    const CellKey key(i, j);
                    const string markup = dataSource->getMarkupForCell(j, i);
                    // A track number is drawn fainter than the rest.
                    SPColor cellFg = rowFg;
                    if (look.dimFirst && j == 0) cellFg = SPColor(rowFg.getR(), rowFg.getG(), rowFg.getB(), 140);
                    if (markup.empty()) {
                        if (!m_cells.empty()) m_cells.erase(key);
                        string text = dataSource->getTextForCell(j, i);
                        g->drawString(text, cellFont, cellFg, left, rowY + 1, colWidth(j), rowH);
                    } else {
                        // Links keep the row's color, so selected, playing and
                        // unplayable rows still read as such.
                        SPTableCell &cell = m_cells[key];
                        cell.setMarkup(markup);
                        cell.paint(g, cellFont, { left, rowY + 1, colWidth(j) - padding, rowH - 1, 0 },
                                   cellFg, cellFg, key == m_hoverCell ? m_hoverLinkUri : string());
                    }
                }
            }
            if (expandable && dataSource->isRowExpandable(i)) {
                // The arrow in front of the first column, the services' icons at the right end.
                if (SPImage *arrow = iconFor(g, isRowExpanded(i) ? "icons/ic_expanded.png" : "icons/ic_expand.png"))
                    g->drawImage(arrow, x + 2, line + 1, 16, 16);
                int badgeX = x + width - 8 - 16;
                for (const string& badge : dataSource->getRowBadges(i)) {
                    if (SPImage *icon = iconFor(g, badge))
                        g->drawImage(icon, badgeX, line + 2, 14, 14);
                    badgeX -= 18;
                }
                if (isRowExpanded(i))
                    paintDetails(g, i, x, line, width, rowFg, look.wrapBand, !look.wrapBand, true);
            }
            rowY += rowSpan(i);
        }
        // Forget the cells of rows that are gone.
        if (!m_cells.empty())
            m_cells.erase(m_cells.lower_bound(CellKey(dataSource->getRowCount(), 0)), m_cells.end());

        if (m_dropIndex >= 0) {
            const int lineY = m_firstRowY + rowTop(m_dropIndex);
            g->fillRectangle(x, lineY - 1, width, 2, SPColor(99, 149, 234, 255));
        }
    }

    int SPTableElement::rowAtY(int absoluteY) const {
        return locate(absoluteY);
    }

    // ── Expansion ────────────────────────────────────────────────────────────
    int SPTableElement::detailHeight(int row) const {
        if (!dataSource || !isRowExpanded(row) || !dataSource->isRowExpandable(row)) return 0;
        const int lines = static_cast<int>(dataSource->getRowDetails(row).size());
        return lines > 0 ? lines * kDetailLineH + 2 * kDetailPad : 0;
    }

    void SPTableElement::applyRowRemap() {
        std::map<int, int> remap;
        if (!dataSource || !dataSource->takeRowRemap(remap)) return;
        const auto moved = [&remap](const std::set<int>& rows) {
            std::set<int> result;
            for (int row : rows) {
                const auto found = remap.find(row);
                if (found != remap.end()) result.insert(found->second);
            }
            return result;
        };
        m_expanded = moved(m_expanded);
        m_selectedRows = moved(m_selectedRows);
        const auto follow = [&remap](int row) {
            const auto found = remap.find(row);
            return found == remap.end() ? -1 : found->second;
        };
        m_anchorRow = follow(m_anchorRow);
        m_cursorRow = follow(m_cursorRow);
        m_lastClickRow = -1;
        m_cells.clear();
        m_hoverCell = CellKey(-1, -1);
    }

    bool SPTableElement::fitHeight() {
        if (!dataSource || !getParentElement()) return false;
        const int headerH = dataSource->showsColumnHeader() ? kRowH : 0;
        const int wanted = 1 + headerH + rowTop(dataSource->getRowCount()) +
                           (dataSource->drawsCard() ? 2 * kCardPad : 0);
        if (wanted == getHeight()) return false;
        setHeight(wanted);
        getParentElement()->pack();
        getParentElement()->invalidate(); // beyond the old bounds too, when the table grew
        return true;
    }

    void SPTableElement::refreshHeights() {
        applyRowRemap();
        m_heights.clear();
        if (!dataSource) return;
        const int rows = dataSource->getRowCount();
        for (int row = 0; row < rows; row++) {
            const int height = dataSource->getRowLook(row).height;
            if (height > 0 && height != kRowH) m_heights[row] = height;
        }
    }

    int SPTableElement::heightOf(int row) const {
        const auto found = m_heights.find(row);
        return found == m_heights.end() ? kRowH : found->second;
    }

    int SPTableElement::rowSpan(int row) const {
        return heightOf(row) + detailHeight(row);
    }

    int SPTableElement::rowTop(int row) const {
        int top = row * kRowH;
        for (const auto& tall : m_heights) {
            if (tall.first >= row) break;
            top += tall.second - kRowH;
        }
        for (int open : m_expanded) {
            if (open >= row) break;
            top += detailHeight(open);
        }
        return top;
    }

    int SPTableElement::locate(int absoluteY, bool *inDetail) const {
        if (inDetail) *inDetail = false;
        if (!dataSource) return -1;
        int offset = absoluteY - m_firstRowY;
        if (offset < 0) return -1;
        const int rowCnt = dataSource->getRowCount();
        // The rows that aren't kRowH tall: the open ones and the ones of their own height.
        std::set<int> special(m_expanded.begin(), m_expanded.end());
        for (const auto& tall : m_heights) special.insert(tall.first);
        int row = 0;
        int top = 0;
        for (int open : special) {
            if (open >= rowCnt) break;
            const int plain = open - row;   // rows of kRowH from row up to the open one
            if (offset < top + plain * kRowH) break;
            top += plain * kRowH;
            row = open;
            const int span = rowSpan(open);
            if (offset < top + span) {
                if (inDetail) *inDetail = offset >= top + heightOf(open);
                return open;
            }
            top += span;
            row = open + 1;
        }
        row += (offset - top) / kRowH;
        return row < rowCnt ? row : -1;
    }

    void SPTableElement::setRowExpanded(int row, bool expanded) {
        if (!dataSource || row < 0 || row >= dataSource->getRowCount()) return;
        if (expanded) {
            if (!dataSource->isRowExpandable(row) || isRowExpanded(row)) return;
            applyRowRemap();
            m_expanded.insert(row);
            dataSource->rowExpanded(row);
        } else if (!m_expanded.erase(row)) {
            return;
        } else {
            applyRowRemap();
            dataSource->rowCollapsed(row);
        }
        applyRowRemap();
        refreshHeights();
        invalidate();
    }

    SPImage *SPTableElement::iconFor(SPGraphicsContext *g, const string& path) {
        if (path.empty()) return nullptr;
        auto found = m_icons.find(path);
        if (found == m_icons.end())
            found = m_icons.emplace(path, std::unique_ptr<SPImage>(g->loadImage(path))).first;  // null: don't retry
        return found->second.get();
    }

    // A block's heading: its picture in the inset, a big title, and a label at the right end.
    void SPTableElement::paintHeading(SPGraphicsContext *g, int row, const SPTableDataSource::RowLook& look,
                                      int fullX, int x, int y, int width, int height, int inset, const SPColor& color) {
        if (inset > 0) {
            const int size = inset - 2 * kCoverMargin;
            const int coverX = fullX + kCoverMargin;
            const int coverY = y + 2;
            // Cover art is a PNG file; without one a plain square stands in.
            SPImage *cover = iconFor(g, look.image);
            if (cover) g->drawImage(cover, coverX, coverY, size, size);
            else g->fillRectangle(coverX, coverY, size, size, SPColor(205, 210, 219, 255));
            // The shadow along the right and bottom edges.
            g->fillRectangle(coverX + size, coverY + 4, 3, size - 4, SPColor(0, 0, 0, 60));
            g->fillRectangle(coverX + 4, coverY + size, size - 4, 3, SPColor(0, 0, 0, 60));
        }
        if (dataSource->supportsRowExpansion() && dataSource->isRowExpandable(row)) {
            if (SPImage *arrow = iconFor(g, isRowExpanded(row) ? "icons/ic_expanded.png" : "icons/ic_expand.png"))
                g->drawImage(arrow, x + 2, y + (height - 16) / 2, 16, 16);
        }
        const SPFontStyle titleFont("Tahoma", 19, 700, false, false);
        const SPFontStyle labelFont("Tahoma", 14, 700, false, false);
        int textW = width - kArrowSlot - 8;
        if (!look.label.empty()) {
            const int labelW = g->measureString(look.label, labelFont).width + 4;
            g->drawString(look.label, labelFont, color, x + width - 12 - labelW, y + (height - 18) / 2 + 4, labelW, 20);
            textW -= labelW + 12;
        }
        const int titleY = y + (height - 24) / 2 + 2;
        const CellKey key(row, 0);   // a heading has no cells, so this one is its title's
        if (look.titleUri.empty()) {
            m_cells.erase(key);
            g->drawString(look.title, titleFont, color, x + kArrowSlot, titleY, textW, 26);
            return;
        }
        // Rich text isn't clipped to its bounds, so a long title is shortened by hand.
        string title = look.title;
        while (!title.empty() && g->measureString(title, titleFont).width > textW) {
            size_t cut = title.size() - 1;
            if (title.size() > 3 && title.compare(title.size() - 3, 3, "...") == 0) cut = title.size() - 4;
            while (cut > 0 && (static_cast<unsigned char>(title[cut]) & 0xC0) == 0x80) --cut; // whole UTF-8 characters
            title = cut > 0 ? title.substr(0, cut) + "..." : string();
        }
        SPTableCell &cell = m_cells[key];
        cell.setMarkup(SPRichText::link(look.titleUri, title));
        cell.paint(g, titleFont, { x + kArrowSlot, titleY, textW, 26, 0 }, color, color,
                   key == m_hoverCell ? m_hoverLinkUri : string());
    }

    // The area of an open row: a darker, rounded band with a border, and one line per detail. It sits
    // under the row, or around it when @p wrap. The band and its lines are drawn apart so a wrapped
    // band can go behind its row.
    void SPTableElement::paintDetails(SPGraphicsContext *g, int row, int x, int y, int width, const SPColor& color,
                                      bool wrap, bool band, bool lines) {
        const vector<SPTableDataSource::Detail> details = dataSource->getRowDetails(row);
        if (details.empty()) return;
        const bool dark = getColorScheme() == SP_COLOR_SCHEME_DARK;
        const int lineH = heightOf(row);
        const int bandTop = wrap ? y : y + lineH;
        const int height = static_cast<int>(details.size()) * kDetailLineH + 2 * kDetailPad + (wrap ? lineH : 0);
        const int left = x + 6, bandW = width - 12, radius = 6;
        if (band) {
            g->fillRoundedRectangle(left, bandTop, bandW, height, radius, dark ? SPColor(0, 0, 0, 90) : SPColor(0, 0, 0, 30));
            g->drawRoundedRectangle(left, bandTop, bandW, height, radius, dark ? SPColor(255, 255, 255, 45) : SPColor(0, 0, 0, 70));
        }
        if (!lines) return;

        const SPFontStyle font("Tahoma", 12, 1, false, false);
        int lineY = y + lineH + kDetailPad;
        for (const auto& detail : details) {
            int textX = left + 12;
            if (SPImage *icon = iconFor(g, detail.icon)) {
                g->drawImage(icon, textX + (kArrowSlot - 15), lineY + 2, 14, 14);
            }
            textX += kArrowSlot + 8;
            const SPColor lineColor = detail.missing ? SPColor(224, 64, 74, 255) : color;
            int textW = bandW - (textX - left) - 8;
            if (!detail.trailing.empty()) {
                const int trailingW = g->measureString(detail.trailing, font).width + 4;
                g->drawString(detail.trailing, font, lineColor, left + bandW - 8 - trailingW, lineY + 1, trailingW, kDetailLineH);
                textW -= trailingW + 8;
            }
            g->drawString(detail.text, font, lineColor, textX, lineY + 1, textW, kDetailLineH);
            lineY += kDetailLineH;
        }
    }

    int SPTableElement::dropIndexAtY(int absoluteY) const {
        if (!dataSource) return 0;
        const int rowCount = dataSource->getRowCount();
        const int offset = absoluteY - m_firstRowY;
        if (offset <= 0) return 0;
        const int row = locate(absoluteY);
        if (row < 0) return rowCount;
        // Over an open row's area the line goes below the row; elsewhere by the row's middle.
        const int into = offset - rowTop(row);
        return row + (into >= kRowH / 2 ? 1 : 0);
    }

    // ── Links ────────────────────────────────────────────────────────────────
    const SPTableCell *SPTableElement::cellAt(int x, int y, CellKey *key) const {
        if (m_cells.empty() || m_colLeft.size() < 2 || x < m_paintX) return nullptr;
        bool inDetail = false;
        const int row = locate(y, &inDetail);
        if (row < 0 || inDetail) return nullptr;
        // The column whose span holds the point.
        int column = static_cast<int>(std::upper_bound(m_colLeft.begin(), m_colLeft.end() - 1, x - m_paintX) -
                                      m_colLeft.begin()) - 1;
        if (column < 0) column = 0;
        if (dataSource->getRowLook(row).kind == SPTableDataSource::RowLook::Heading) column = 0;
        const CellKey found(row, column);
        const auto it = m_cells.find(found);
        if (it == m_cells.end()) return nullptr;
        if (key) *key = found;
        return &it->second;
    }

    string SPTableElement::linkAt(int x, int y) const {
        const SPTableCell *cell = cellAt(x, y);
        return cell ? cell->uriAt(x, y) : string();
    }

    void SPTableElement::clearLinkHover() {
        m_hoverCell = CellKey(-1, -1);
        SPElement::clearLinkHover();
    }

    // ── Mouse click → row selection + double-click / right-click detection ──────
    void SPTableElement::mouseDown(SPObject* sender, SPEventArgs* e) {
        auto *me = dynamic_cast<SPMouseEventArgs *>(e);
        if (!me || !dataSource) return;
        s_keyTarget = this;   // this table takes the keys now

        // A left press on a link belongs to the link: it is followed when the
        // button comes up on it again, and does not select or drag the row.
        m_pressedLink.clear();
        if (me->getButton() == 0) {
            CellKey key;
            const SPTableCell *cell = cellAt(me->getX(), me->getY(), &key);
            const string link = cell ? cell->uriAt(me->getX(), me->getY()) : string();
            if (!link.empty()) {
                m_pressedLink = link;
                m_pressedCell = key;
                // Keep the hand while the button is down, even off the link.
                setMouseCapture(this);
                this->claimLinkHover(link);
                return;
            }
        }

        bool inDetail = false;
        int rowIdx = locate(me->getY(), &inDetail);
        int rowCnt = dataSource->getRowCount();

        if (rowIdx < 0 || rowIdx >= rowCnt) return;

        // The arrow opens or closes the row's area; it doesn't select.
        if (me->getButton() == 0 && !inDetail && dataSource->supportsRowExpansion() &&
            dataSource->isRowExpandable(rowIdx) &&
            me->getX() >= m_paintX && me->getX() < m_paintX + kArrowSlot) {
            setRowExpanded(rowIdx, !isRowExpanded(rowIdx));
            return;
        }

        // ── Right-click → select row + fire "rowrightclicked" ─────────────
        if (me->getButton() == 1) {
            // A right-click inside a multi-row selection acts on the selection.
            if (!m_selectedRows.count(rowIdx)) {
                m_selectedRows.clear();
                m_selectedRows.insert(rowIdx);
            }
            m_anchorRow = m_cursorRow = rowIdx;
            m_showCursor = false;
            this->invalidate();
            auto* args = new SPTableRowEventArgs(rowIdx);
            this->dispatchEvent("rowrightclicked", args, this);
            delete args;
            return;
        }

        // ── Double-click detection ─────────────────────────────────────────
        auto now = ClockType::now();
        auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            now - m_lastClickTime).count();

        if (rowIdx == m_lastClickRow && elapsedMs < kDblClickMs) {
            // Double-click confirmed on same row → dispatch "rowdblclicked",
            // or "rowdetaildblclicked" when it was on a line of the open area.
            int detail = -1;
            if (inDetail) {
                const int into = me->getY() - m_firstRowY - rowTop(rowIdx) - heightOf(rowIdx) - kDetailPad;
                detail = std::max(0, into / kDetailLineH);
            }
            auto* dblArgs = new SPTableRowEventArgs(rowIdx, detail);
            this->dispatchEvent(inDetail ? "rowdetaildblclicked" : "rowdblclicked", dblArgs, this);
            delete dblArgs;
            m_lastClickRow  = -1;
            m_lastClickTime = ClockType::time_point{};
        } else {
            m_lastClickRow  = rowIdx;
            m_lastClickTime = now;
        }

        // ── Selection update ───────────────────────────────────────────────
        pruneSelection();
        if (me->getShiftDown() && m_anchorRow >= 0) {
            // Shift: the range from the anchor to here, which stays put. With
            // Ctrl as well the range joins the rows already picked.
            if (!me->getCmdDown()) m_selectedRows.clear();
            selectRange(m_anchorRow, rowIdx);
            m_cursorRow = rowIdx;
        } else {
            if (me->getCmdDown()) {
                if (m_selectedRows.count(rowIdx))
                    m_selectedRows.erase(rowIdx);
                else
                    m_selectedRows.insert(rowIdx);
            } else if (!m_selectedRows.count(rowIdx)) {
                m_selectedRows.clear();
                m_selectedRows.insert(rowIdx);
            }
            m_anchorRow = m_cursorRow = rowIdx;
        }
        m_showCursor = false;
        this->invalidate();

        // A press on a selected row may turn into a drag. Capture the mouse so
        // the release is seen even when it happens outside the table.
        if (m_selectedRows.count(rowIdx)) {
            m_pressed = true;
            m_pressX  = me->getX();
            m_pressY  = me->getY();
            setMouseCapture(this);
        }
    }

    // ── Drag source ───────────────────────────────────────────────────────────
    void SPTableElement::mouseMove(SPObject* /*sender*/, SPEventArgs* e) {
        auto *me = dynamic_cast<SPMouseEventArgs *>(e);
        if (!me) return;
        if (!m_pressedLink.empty()) {
            this->claimLinkHover(m_pressedLink);
            return;
        }
        if (!m_pressed) {
            CellKey key;
            const SPTableCell *cell = cellAt(me->getX(), me->getY(), &key);
            const string link = cell ? cell->uriAt(me->getX(), me->getY()) : string();
            if (!link.empty()) {
                if (key != m_hoverCell) {
                    m_hoverCell = key;
                    this->invalidate();
                }
                this->claimLinkHover(link);
            }
            return;
        }
        if (std::abs(me->getX() - m_pressX) < kDragThreshold &&
            std::abs(me->getY() - m_pressY) < kDragThreshold)
            return;
        startDrag();
    }

    void SPTableElement::mouseUp(SPObject* /*sender*/, SPEventArgs* e) {
        if (!m_pressedLink.empty()) {
            const string pressed = m_pressedLink;
            m_pressedLink.clear();
            if (s_capturedElement == this) releaseMouseCapture();
            auto *me = dynamic_cast<SPMouseEventArgs *>(e);
            CellKey key;
            const SPTableCell *cell = me ? cellAt(me->getX(), me->getY(), &key) : nullptr;
            if (cell && me->getButton() == 0 && key == m_pressedCell &&
                cell->uriAt(me->getX(), me->getY()) == pressed)
                this->activateLink(pressed);   // may refill or hide the table
            return;
        }
        if (!m_pressed) return;
        m_pressed = false;
        if (s_capturedElement == this) releaseMouseCapture();
    }

    void SPTableElement::startDrag() {
        m_pressed = false;
        if (s_capturedElement == this) releaseMouseCapture();
        if (!dataSource) return;

        SPDragData data;
        data.uris = dataSource->getDragUris(getSelectedRows());
        if (data.uris.empty()) return;
        data.source = this;

        // The OS runs the drag and takes the button release with it, so the
        // pressed state the mouse-down left on the way here is undone by hand.
        SPDragDrop::start(this, std::move(data));
        for (SPElement* element = this; element; element = element->getParentElement())
            element->setState(SP_STATE_NORMAL);
    }

    // ── Drop target ───────────────────────────────────────────────────────────
    bool SPTableElement::dragOver(int /*x*/, int y, const SPDragData& data) {
        if (!m_dropFilter || !m_dropHandler || !m_dropFilter(data)) {
            setDropIndex(-1);
            return false;
        }
        setDropIndex(dropIndexAtY(y));
        return true;
    }

    void SPTableElement::dragLeave() {
        setDropIndex(-1);
    }

    bool SPTableElement::drop(int /*x*/, int y, const SPDragData& data) {
        setDropIndex(-1);
        if (!m_dropFilter || !m_dropHandler || !m_dropFilter(data)) return false;
        return m_dropHandler(data, dropIndexAtY(y));
    }

    // ── Selection helpers ─────────────────────────────────────────────────────
    void SPTableElement::selectRange(int from, int to) {
        if (from > to) std::swap(from, to);
        for (int row = from; row <= to; ++row) m_selectedRows.insert(row);
    }

    // Rows can go while the table is not looking (a refresh, a delete elsewhere).
    void SPTableElement::pruneSelection() {
        const int rowCnt = dataSource ? dataSource->getRowCount() : 0;
        m_selectedRows.erase(m_selectedRows.lower_bound(rowCnt), m_selectedRows.end());
        if (m_anchorRow >= rowCnt) m_anchorRow = rowCnt - 1;
        if (m_cursorRow >= rowCnt) m_cursorRow = rowCnt - 1;
        m_expanded.erase(m_expanded.lower_bound(rowCnt), m_expanded.end());
    }

    void SPTableElement::selectAll() {
        if (!dataSource) return;
        const int rowCnt = dataSource->getRowCount();
        m_selectedRows.clear();
        if (rowCnt > 0) selectRange(0, rowCnt - 1);
        m_anchorRow = rowCnt > 0 ? 0 : -1;
        m_cursorRow = rowCnt - 1;
        m_showCursor = false;
        invalidate();
    }

    // ── Delete and undo ───────────────────────────────────────────────────────
    bool SPTableElement::deleteSelectedRows() {
        if (!m_remove || !dataSource) return false;
        pruneSelection();
        const std::vector<int> rows = getSelectedRows();   // ascending
        if (rows.empty()) return false;
        if (m_confirm && !m_confirm(rows)) return false;

        std::function<void()> undo = m_remove(rows);
        if (!undo) return false;
        m_history.push_back({ std::move(undo), rows });
        if (m_history.size() > kMaxHistory)
            m_history.erase(m_history.begin());

        // Land on the row that took the place of the first one deleted, so
        // Delete can be pressed again to go on down the list.
        m_selectedRows.clear();
        const int rowCnt = dataSource->getRowCount();
        if (rowCnt > 0) {
            const int next = std::min(rows.front(), rowCnt - 1);
            m_selectedRows.insert(next);
            m_anchorRow = m_cursorRow = next;
        } else {
            m_anchorRow = m_cursorRow = -1;
        }
        m_showCursor = false;
        invalidate();
        return true;
    }

    bool SPTableElement::undo() {
        if (m_history.empty()) return false;
        Deletion last = std::move(m_history.back());
        m_history.pop_back();
        last.undo();

        // Select what came back.
        const int rowCnt = dataSource ? dataSource->getRowCount() : 0;
        m_selectedRows.clear();
        for (int row : last.rows)
            if (row < rowCnt) m_selectedRows.insert(row);
        m_anchorRow = m_selectedRows.empty() ? -1 : *m_selectedRows.begin();
        m_cursorRow = m_selectedRows.empty() ? -1 : *m_selectedRows.rbegin();
        m_showCursor = false;
        invalidate();
        return true;
    }

    // ── Keyboard ──────────────────────────────────────────────────────────────
    // ── Clipboard ─────────────────────────────────────────────────────────────
    namespace {
    SPGraphicsContext *graphicsOf(SPElement *element) {
        Space *space = element->getSpace();
        return space ? space->getGraphicsContext() : nullptr;
    }
    }

    bool SPTableElement::copySelectedRows() {
        if (!dataSource) return false;
        pruneSelection();
        SPGraphicsContext *graphics = graphicsOf(this);
        if (!graphics) return false;
        SPDataTransfer data;
        data.uris = dataSource->getDragUris(getSelectedRows());
        return !data.empty() && graphics->setClipboard(data);
    }

    bool SPTableElement::cutSelectedRows() {
        if (!m_remove || !copySelectedRows()) return false;
        return deleteSelectedRows();
    }

    bool SPTableElement::canPaste() {
        SPGraphicsContext *graphics = graphicsOf(this);
        if (!graphics || !m_dropFilter || !m_dropHandler) return false;
        SPDragData data;
        if (!graphics->getClipboard(data) || data.empty()) return false;
        return m_dropFilter(data);
    }

    bool SPTableElement::pasteFromClipboard() {
        SPGraphicsContext *graphics = graphicsOf(this);
        if (!graphics || !dataSource || !m_dropFilter || !m_dropHandler) return false;
        SPDragData data;   // no source: the rows are added as copies
        if (!graphics->getClipboard(data) || data.empty() || !m_dropFilter(data)) return false;

        pruneSelection();
        const int before = dataSource->getRowCount();
        const int index = m_selectedRows.empty() ? before : *m_selectedRows.rbegin() + 1;
        if (!m_dropHandler(data, index)) return false;

        // Land on what came in, when the table already shows it.
        const int count = static_cast<int>(data.uris.size());
        if (dataSource->getRowCount() >= before + count) {
            std::vector<int> pasted;
            for (int i = 0; i < count; ++i) pasted.push_back(index + i);
            setSelectedRows(pasted);
        }
        return true;
    }

    bool SPTableElement::isOnScreen() {
        for (SPElement *e = this; e; e = e->getParentElement())
            if (!e->isVisible()) return false;
        return true;
    }

    bool SPTableElement::handleKey(const SPKeyEventArgs& key) {
        const int  code  = key.getKeyCode();
        const bool cmd   = key.getCmdDown();
        const bool shift = key.getShiftDown();
        const int  rowCnt = dataSource->getRowCount();
        pruneSelection();

        if (cmd && code == SPKeyEventArgs::KeyZ && !shift) return undo();
        if (cmd && code == SPKeyEventArgs::KeyA) { selectAll(); return true; }
        if (cmd && !shift && code == SPKeyEventArgs::KeyC) return copySelectedRows();
        if (cmd && !shift && code == SPKeyEventArgs::KeyX) return cutSelectedRows();
        if (cmd && !shift && code == SPKeyEventArgs::KeyV) return pasteFromClipboard();
        if (code == SPKeyEventArgs::KeyDelete && !cmd) return deleteSelectedRows();
        if (rowCnt == 0) return false;

        if (cmd && code == SPKeyEventArgs::KeySpace) {
            // Pick the cursor row in or out of the selection.
            if (m_cursorRow < 0) return false;
            if (!m_selectedRows.erase(m_cursorRow)) m_selectedRows.insert(m_cursorRow);
            m_anchorRow = m_cursorRow;
            m_showCursor = true;
            invalidate();
            return true;
        }
        if (code != SPKeyEventArgs::KeyUp && code != SPKeyEventArgs::KeyDown) return false;

        const int from = m_cursorRow < 0 ? (code == SPKeyEventArgs::KeyDown ? -1 : rowCnt) : m_cursorRow;
        const int next = std::max(0, std::min(rowCnt - 1, from + (code == SPKeyEventArgs::KeyDown ? 1 : -1)));
        if (shift) {
            // The range from the anchor to the new cursor row: it grows away
            // from the anchor and shrinks back towards it.
            if (m_anchorRow < 0) m_anchorRow = next;
            m_selectedRows.clear();
            selectRange(m_anchorRow, next);
            m_showCursor = false;
        } else if (cmd) {
            m_showCursor = true;   // move only the cursor; Ctrl+Space picks
        } else {
            m_selectedRows.clear();
            m_selectedRows.insert(next);
            m_anchorRow = next;
            m_showCursor = false;
        }
        m_cursorRow = next;
        invalidate();
        return true;
    }

    void SPTableElement::processEvent(const SPEvent& event) {
        if (event.type == "keydown") {
            auto *ke = dynamic_cast<SPKeyEventArgs *>(event.args);
            if (!ke || !dataSource) return;
            // Another element (the sidebar tree) has the keyboard focus.
            if (getFocusedElement() != nullptr && getFocusedElement() != this) return;
            // One table takes the keys: the one last clicked while it is on
            // screen, else the first one that sees the key.
            if (s_keyTarget != this) {
                if (s_keyTarget && s_keyTarget->isOnScreen()) return;
                s_keyTarget = this;
            }
            handleKey(*ke);
            return;
        }
        SPElement::processEvent(event);
    }
}

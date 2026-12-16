// An auto-height table whose rows changed draws them in the same frame: a frame
// left blank while it resizes shows as a flicker.
#include "SPGraphicsContext.h"
#include "SPTableDataSource.h"
#include "SPTableElement.h"
#include "SPVBoxElement.h"

#include <cstdio>
#include <string>
#include <vector>

using namespace space;

namespace {

class Rows final : public SPTableDataSource {
public:
    int count = 0;
    int getRowCount() override { return count; }
    int getColumnCount() override { return 1; }
    std::string getTextForColumn(int) override { return ""; }
    std::string getTextForCell(int, int row) override { return "row " + std::to_string(row); }
    std::string getRowUri(int) override { return ""; }
    bool showsColumnHeader() override { return false; }
    RowLook getRowLook(int) override {
        RowLook look;
        look.striped = false; // the stripes are the skin's, and there is none here
        return look;
    }
};

class Recorder final : public SPGraphicsContext {
public:
    std::vector<std::string> drawn;
    void drawString(const std::string& text, SPFontStyle, SPColor, int, int, int, int) override { drawn.push_back(text); }
};

int failures = 0;
void check(bool ok, const char* what) {
    if (ok) return;
    std::printf("FAILED: %s\n", what);
    ++failures;
}

} // namespace

int main() {
    Rows rows;
    auto* section = new SPVBoxElement();
    section->setWidth(400);
    section->setHeight(300);
    section->setColorScheme(SP_COLOR_SCHEME_LIGHT); // a window would give it one
    auto* table = new SPTableElement(section, &rows);
    table->autoHeight = true;
    table->fullView = false; // as the release views have it; the empty rows need a skin
    table->setFlex(0);
    section->appendChild(table);
    section->pack();

    Recorder g;
    for (const int count : {0, 3, 30, 2}) {
        rows.count = count;
        g.drawn.clear();
        table->paint(0, 0, &g);
        check(static_cast<int>(g.drawn.size()) == count, "every row is drawn in the first frame after a change");
    }
    return failures ? 1 : 0;
}

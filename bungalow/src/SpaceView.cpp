#include "SpaceView.h"
#include "SPSpiderViewElement.h"

#include <iostream>
#include <regex>

namespace space {
    namespace views {
        SpaceView::SpaceView() {
        }

        SpaceView::SpaceView(SPElement *parent)
            : SPSpiderViewElement(parent)
        {
            this->clipView = false;
        }

        string SpaceView::getType() {
            return "spaceview";
        }
        // Only what it has a template for; anything else is for another view,
        // or for nothing at all, which MainWindow::navigate reports.
        bool SpaceView::acceptsUri(const string& value) {
            return !SPElement::templateFor(value).empty();
        }
        void SpaceView::navigate(const string& value) {
            this->setUri(value);
          	this->setAttribute("src", value);
        }

        SpaceView::~SpaceView()
        {
        }
    }
}

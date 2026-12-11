#include "SPInfoBarElement.h"

#include "SPButtonElement.h"
#include "SPColor.h"
#include "SPEventArgs.h"
#include "SPGraphicsContext.h"
#include "SPSkin.h"
#include "SPTimer.h"

#include <algorithm>
#include <optional>

namespace space {
    namespace {
        constexpr int kPadding = 10;       // left and right of the content
        constexpr int kIconSize = 16;
        constexpr int kIconGap = 8;        // between the icon and the message
        constexpr int kButtonHeight = 22;
        constexpr int kButtonGap = 6;
        constexpr int kCloseWidth = 22;
        constexpr int kMinActionWidth = 60;
        constexpr int kDefaultHeight = 32;
        // The flash: lit, unlit, lit, unlit, lit, each this long; one second in all.
        constexpr int kFlashSteps = 5;
        constexpr int kFlashStepMs = 200;

        /// Fill when the skin has no sprite for the status, and icon colour on a sprite.
        SPColor statusColor(SPInfoBarStatus status) {
            switch (status) {
            case SPInfoBarStatus::Warning: return SPColor(232, 113, 10, 255);  // orange
            case SPInfoBarStatus::Error:   return SPColor(217, 48, 37, 255);   // red
            case SPInfoBarStatus::Info:    break;
            }
            return SPColor(30, 111, 217, 255);                                 // blue
        }

        /// A filled circle with an "i" knocked out of it.
        void drawInfoIcon(SPGraphicsContext *c, int x, int y, SPColor color, SPColor glyph) {
            c->fillRoundedRectangle(x, y, kIconSize, kIconSize, kIconSize / 2, color);
            c->fillRectangle(x + 7, y + 3, 2, 2, glyph);   // dot
            c->fillRectangle(x + 7, y + 6, 2, 7, glyph);   // stem
        }

        /// A pole with a two-step pennant, so the flag reads as waving.
        void drawFlagIcon(SPGraphicsContext *c, int x, int y, SPColor color) {
            c->fillRectangle(x + 2, y + 1, 2, 15, color);  // pole
            c->fillRectangle(x + 4, y + 1, 5, 7, color);
            c->fillRectangle(x + 9, y + 2, 5, 7, color);
        }
    }

    SPInfoBarElement::SPInfoBarElement(SPElement *parent) : SPElement(parent) {
        this->setTagName("infobar");
        this->setHeight(kDefaultHeight);

        m_actionButton = new SPButtonElement(this);
        m_actionButton->setHeight(kButtonHeight);
        m_actionButton->addEventListener("click",
            SPCallback(&SPInfoBarElement::onActionClicked), this, m_actionButton);
        m_actionButton->hide();
        this->appendChild(m_actionButton);

        m_closeButton = new SPButtonElement(this);
        m_closeButton->setInnerText("x");
        m_closeButton->setWidth(kCloseWidth);
        m_closeButton->setHeight(kButtonHeight);
        m_closeButton->addEventListener("click",
            SPCallback(&SPInfoBarElement::onCloseClicked), this, m_closeButton);
        this->appendChild(m_closeButton);
    }

    SPInfoBarElement::~SPInfoBarElement() = default;

    string SPInfoBarElement::toString(SPInfoBarStatus status) {
        switch (status) {
        case SPInfoBarStatus::Warning: return "warning";
        case SPInfoBarStatus::Error:   return "error";
        case SPInfoBarStatus::Info:    break;
        }
        return "info";
    }

    SPInfoBarStatus SPInfoBarElement::parseStatus(const string& value) {
        if (value == "warning") return SPInfoBarStatus::Warning;
        if (value == "error") return SPInfoBarStatus::Error;
        return SPInfoBarStatus::Info;
    }

    string SPInfoBarElement::getSkinPart() {
        return toString(this->getStatus());
    }

    // The status, action label and closability live in attributes, so XUL can
    // set them too; pack() applies them to the buttons.
    SPInfoBarStatus SPInfoBarElement::getStatus() {
        return parseStatus(this->getStringAttribute("status", "info"));
    }

    void SPInfoBarElement::setStatus(SPInfoBarStatus status) {
        this->set("status", toString(status));
        this->invalidate();
    }

    void SPInfoBarElement::setMessage(const string& message) {
        this->setInnerText(message);
        this->invalidate();
    }

    void SPInfoBarElement::setActionLabel(const string& label) {
        this->set("action", label);
        this->pack();
        this->invalidate();
    }

    bool SPInfoBarElement::isClosable() {
        return this->getStringAttribute("closable", "true") != "false";
    }

    void SPInfoBarElement::setClosable(bool closable) {
        this->set("closable", closable ? "true" : "false");
        this->pack();
        this->invalidate();
    }

    void SPInfoBarElement::show(SPInfoBarStatus status, const string& message) {
        this->set("status", toString(status));
        this->setInnerText(message);
        this->show();
        this->flash();
    }

    void SPInfoBarElement::flash() {
        const int generation = ++m_flashGeneration;
        m_flashStep = 0;
        m_flashLit = true;
        this->invalidate();
        this->scheduleFlashStep(generation);
    }

    void SPInfoBarElement::scheduleFlashStep(int generation) {
        std::weak_ptr<bool> alive = m_alive;
        const bool scheduled = timer::after(kFlashStepMs, [this, alive, generation] {
            if (alive.expired() || generation != m_flashGeneration) return;
            ++m_flashStep;
            m_flashLit = m_flashStep < kFlashSteps && m_flashStep % 2 == 0;
            this->invalidate();
            if (m_flashStep < kFlashSteps) this->scheduleFlashStep(generation);
        });
        // Without a scheduler there is no flash, only the bar.
        if (!scheduled) m_flashLit = false;
    }

    void SPInfoBarElement::show() {
        const bool wasVisible = this->isVisible();
        SPElement::show();
        if (wasVisible) {
            this->pack();
            this->invalidate();
        } else {
            this->relayoutParent();
        }
    }

    void SPInfoBarElement::hide() {
        ++m_flashGeneration;
        m_flashLit = false;
        if (!this->isVisible()) return;
        SPElement::hide();
        this->relayoutParent();
    }

    void SPInfoBarElement::relayoutParent() {
        SPElement *parent = this->getParentElement();
        if (!parent) return;
        parent->pack();
        parent->invalidate();
    }

    int SPInfoBarElement::onCloseClicked(SPObject *, SPEventArgs *) {
        this->hide();
        SPEventArgs args(this);
        this->notify("dismiss", this, &args);
        return 0;
    }

    int SPInfoBarElement::onActionClicked(SPObject *, SPEventArgs *) {
        SPEventArgs args(this);
        this->notify("action", this, &args);
        return 0;
    }

    void SPInfoBarElement::pack() {
        SPElement::pack();
        const int buttonY = (std::max)(0, (this->getHeight() - kButtonHeight) / 2);
        int right = this->getWidth() - kPadding;

        if (this->isClosable()) {
            m_closeButton->setVisible(true);
            right -= kCloseWidth;
            m_closeButton->setX(right);
            m_closeButton->setY(buttonY);
            right -= kButtonGap;
        } else {
            m_closeButton->setVisible(false);
        }

        const string action = this->getStringAttribute("action", "");
        if (!action.empty()) {
            m_actionButton->setInnerText(action);
            m_actionButton->setVisible(true);
            const int width = (std::max)(kMinActionWidth, m_actionButton->getTextBounds().width + 24);
            m_actionButton->setWidth(width);
            right -= width;
            m_actionButton->setX(right);
            m_actionButton->setY(buttonY);
            right -= kButtonGap;
        } else {
            m_actionButton->setVisible(false);
        }

        m_textRight = right;
    }

    void SPInfoBarElement::paint(int x, int y, int width, int height, SPGraphicsContext *c) {
        const SPInfoBarStatus status = this->getStatus();
        const SPColor fill = statusColor(status);

        // The skin draws the sp-infobar::<status> sprite; without one the bar
        // is a plain fill in the status colour.
        // While the flash is lit, the plain status colour stands in for the sprite.
        SPSkin *skin = this->getSkin();
        const bool skinned = !m_flashLit && skin &&
                             skin->drawElement(c, this, "", sp_rectangle { x, y, width, height, 0 });
        if (!skinned)
            c->fillRectangle(x, y, width, height, fill);

        const SPColor white(255, 255, 255, 255);
        std::optional<SPColor> skinText = skin && skinned ? skin->getTextColor(this, "") : std::nullopt;
        // The stock sprites are light, the plain fills saturated.
        const SPColor textColor = skinText.value_or(skinned ? SPColor(26, 26, 26, 255) : white);
        // On a sprite the icon carries the status colour; on the plain fill,
        // which already does, it takes the text colour.
        const SPColor iconColor = skinned ? fill : textColor;

        const int iconX = x + kPadding;
        const int iconY = y + (height - kIconSize) / 2;
        if (status == SPInfoBarStatus::Info)
            drawInfoIcon(c, iconX, iconY, iconColor, skinned ? white : fill);
        else
            drawFlagIcon(c, iconX, iconY, iconColor);

        const string message = this->getMessage();
        if (message.empty()) return;
        const int textX = iconX + kIconSize + kIconGap;
        const int available = x + m_textRight - textX;
        if (available <= 0) return;
        const SPFontStyle font = this->getFontStyle();
        const sp_rectangle size = c->measureString(message, font);
        c->drawString(message, font, textColor, textX, y + (height - size.height) / 2,
                      (std::min)(size.width, available), size.height);
    }
}

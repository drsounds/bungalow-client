#ifndef SP_INFOBAR_ELEMENT_H
#define SP_INFOBAR_ELEMENT_H

#include "SPElement.h"

namespace space {
    class SPButtonElement;

    enum class SPInfoBarStatus { Info, Warning, Error };

    /// A one-line notice strip, like the bar Spotify shows between its header
    /// and the main area: a status icon, a message, an optional action button
    /// and a dismiss button.
    ///
    /// The status picks the icon and the skin selector:
    ///   info     blue    info icon   sp-infobar::info
    ///   warning  orange  flag        sp-infobar::warning
    ///   error    red     flag        sp-infobar::error
    /// The selector's color property sets the message colour. A skin without
    /// the selector gets a plain fill in the status colour.
    ///
    /// In XUL the message is the inner text:
    ///   <infobar status="warning" closable="false">You are offline.</infobar>
    ///
    /// Events: "dismiss" after the user closes the bar, "action" when the
    /// action button is clicked. Showing or hiding the bar re-lays out its
    /// parent, so the content below moves to make room.
    class SPInfoBarElement : public SPElement {
    public:
        explicit SPInfoBarElement(SPElement *parent);
        ~SPInfoBarElement() override;

        string getType() override { return "infobar"; }
        /// "info", "warning" or "error", for the sp-infobar::<part> selector.
        string getSkinPart() override;

        SPInfoBarStatus getStatus();
        void setStatus(SPInfoBarStatus status);
        string getMessage() { return this->getInnerText(); }
        void setMessage(const string& message);
        /// Label of the action button; empty hides the button.
        void setActionLabel(const string& label);
        bool isClosable();
        void setClosable(bool closable);

        /// Sets the status and message and shows the bar.
        void show(SPInfoBarStatus status, const string& message);
        void show() override;
        void hide() override;

        void pack() override;
        using SPElement::paint;
        void paint(int x, int y, int width, int height, SPGraphicsContext *c) override;

        static string toString(SPInfoBarStatus status);
        /// "warning" and "error" map to their status; anything else is Info.
        static SPInfoBarStatus parseStatus(const string& value);

    private:
        int onCloseClicked(SPObject *sender, SPEventArgs *args);
        int onActionClicked(SPObject *sender, SPEventArgs *args);
        void relayoutParent();

        SPButtonElement *m_actionButton = nullptr;
        SPButtonElement *m_closeButton = nullptr;
        int m_textRight = 0;  ///< the message stops here, left of the buttons
    };
}

#endif // SP_INFOBAR_ELEMENT_H

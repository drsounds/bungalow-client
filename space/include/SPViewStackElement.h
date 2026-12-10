#ifndef VIEWSTACKELEMENT_H
#define VIEWSTACKELEMENT_H
#include "SPVBoxElement.h"
#include <stack>
#include <string>
using namespace std;
namespace space {
    class SPElement;
    class SPViewElement;
    class SPViewStackElement : public SPVBoxElement {
    private:
        std::stack<string> history;
        std::stack<string> future;
        SPViewElement *activeView;
        string currentUri;

        enum class NavigationIntent { Normal, Back, Forward };
        void navigateInternal(const string& uri, NavigationIntent intent = NavigationIntent::Normal);
        int onTabBarToolButton(SPObject *sender, SPEventArgs *e);

    public:
        virtual void pack() override;
        virtual string getType() override {
            return "viewstack";
        }
        SPViewStackElement();
        SPViewStackElement(SPElement *parent);
        void registerView(SPViewElement *view);
        // Shows the view that accepts the uri; does nothing when none does.
        void navigate(const string& uri);
        // Whether any view accepts the uri.
        bool canNavigate(const string& uri);
        void goBack();
        void goForward();
        bool canGoBack() const;
        bool canGoForward() const;
        string getCurrentUri() const;
        virtual void appendChild(SPNode *child) override;
    };
}
#endif // VIEWSTACKELEMENT_H

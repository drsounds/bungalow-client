#pragma once

#include "app/library/MusicBrowseView.h"

namespace space {
    namespace views {

        /**
         * LabelDetailView  —  bungalow:library:label:<id>
         *
         * The releases the label carries and the tracks on them. Edit /
         * Delete in the tab bar act on the label.
         */
        class LabelDetailView : public MusicBrowseView {
        public:
            LabelDetailView(SPElement* parent, Database* db);

            bool        acceptsUri(const std::string& uri) override;
            std::string getType() override { return "labeldetailview"; }

        protected:
            void navigate(const std::string& uri) override;
            void reload() override;
            void onActivate(Page& page, int row) override;
            void onContextMenu(Page& page, int row) override;
            void onToolButton(const std::string& id) override;

        private:
            int64_t m_labelId = 0;
        };

    } // namespace views
} // namespace space

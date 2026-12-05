#pragma once

#include "app/library/MusicBrowseView.h"

namespace space {
    namespace views {

        /**
         * LabelsLibraryView  —  bungalow:library:labels
         *
         * Every record label in the library with how many releases and tracks
         * carry it. + adds a label; double-click opens the label page;
         * right-click offers Open / Edit / Delete.
         */
        class LabelsLibraryView : public MusicBrowseView {
        public:
            LabelsLibraryView(SPElement* parent, Database* db);

            bool        acceptsUri(const std::string& uri) override;
            std::string getType() override { return "labelslibraryview"; }

        protected:
            void reload() override;
            void onActivate(Page& page, int row) override;
            void onContextMenu(Page& page, int row) override;
            void onToolButton(const std::string& id) override;
        };

    } // namespace views
} // namespace space

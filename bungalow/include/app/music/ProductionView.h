#pragma once

#include "app/library/MusicBrowseView.h"
#include "models/SPProduction.h"

namespace space::views {

class ProductionView : public MusicBrowseView {
public:
    ProductionView(SPElement* parent, Database* db, SPProductionKind kind);
    bool acceptsUri(const std::string& uri) override;

protected:
    void reload() override;
    void onActivate(Page& page, int row) override;
    void onContextMenu(Page& page, int row) override;
    void onToolButton(const std::string& id) override;
private:
    void edit(SPProduction entity, bool adding);
    void manageFiles(const SPProduction& entity);
    void manageProjects(const SPProduction& entity);
    void manageProjectItems(const SPProduction& project);
    void contextMenu(Page& page, int row);
    SPProductionKind m_kind;
};

} // namespace space::views

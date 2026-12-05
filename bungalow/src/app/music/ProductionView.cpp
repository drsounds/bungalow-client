#include "app/music/ProductionView.h"

#include "BungalowApp.h"
#include "Database.h"
#include "PlatformUi.h"
#include "SPTabBarElement.h"
#include "SPTableElement.h"
#include "models/SPDBConnection.h"

#include <algorithm>
#include <filesystem>
#include <iostream>
#include <memory>
#include <stdexcept>

namespace space::views {
namespace {

const char* plural(SPProductionKind kind) {
    switch (kind) {
    case SPProductionKind::Composition: return "Compositions";
    case SPProductionKind::Melody: return "Melodies";
    case SPProductionKind::Lyrics: return "Lyrics";
    case SPProductionKind::Work: return "Works";
    case SPProductionKind::Project: return "Projects";
    }
    throw std::invalid_argument("Unknown production entity kind");
}

const char* singular(SPProductionKind kind) {
    switch (kind) {
    case SPProductionKind::Composition: return "Composition";
    case SPProductionKind::Melody: return "Melody";
    case SPProductionKind::Lyrics: return "Lyrics";
    case SPProductionKind::Work: return "Work";
    case SPProductionKind::Project: return "Project";
    }
    throw std::invalid_argument("Unknown production entity kind");
}

std::string productionUri(SPProductionKind kind) {
    switch (kind) {
    case SPProductionKind::Composition: return "bungalow:music:production:compositions";
    case SPProductionKind::Melody: return "bungalow:music:production:melodies";
    case SPProductionKind::Lyrics: return "bungalow:music:production:lyrics";
    case SPProductionKind::Work: return "bungalow:music:production:works";
    case SPProductionKind::Project: return "bungalow:music:production:projects";
    }
    throw std::invalid_argument("Unknown production entity kind");
}

const char* pattern(SPProductionKind kind) {
    switch (kind) {
    case SPProductionKind::Composition:
    case SPProductionKind::Melody: return "*.mid";
    case SPProductionKind::Lyrics: return "*.txt";
    case SPProductionKind::Project: return "*.flp;*.lmms;*.zip";
    case SPProductionKind::Work: break;
    }
    throw std::invalid_argument("Works do not have file attachments");
}

void reportError(const std::exception& error) {
    if (auto* app = BungalowApp::current())
        app->showError(error.what());
    else
        std::cerr << "Production: " << error.what() << '\n';
}

class ProductionRow : public MusicEntity {
public:
    ProductionRow(SPProduction entity, size_t fileCount, size_t projectCount)
        : entity(std::move(entity)), fileCount(fileCount), projectCount(projectCount) {}
    std::string id() const override { return std::to_string(entity.id); }
    std::string name() const override { return entity.name; }
    std::string uri() const override { return productionUri(entity.kind()) + "#item-" + id(); }
    bool isPlayable() const override { return true; }
    std::string text(MusicColumn column) const override {
        if (column == MusicColumn::FileCount && entity.kind() != SPProductionKind::Work)
            return std::to_string(fileCount);
        if (column == MusicColumn::ProjectCount && entity.kind() != SPProductionKind::Project)
            return std::to_string(projectCount);
        return MusicEntity::text(column);
    }

    SPProduction entity;
    size_t fileCount;
    size_t projectCount;
};

bool contains(const std::vector<SPProduction>& entities, int64_t id) {
    return std::any_of(entities.begin(), entities.end(),
                       [id](const SPProduction& entity) { return entity.id == id; });
}

} // namespace

ProductionView::ProductionView(SPElement* parent, Database* db, SPProductionKind kind)
    : MusicBrowseView(parent, db), m_kind(kind) {
    auto& page = addPage("list", plural(kind), productionUri(kind),
                         {MusicColumn::Name, MusicColumn::FileCount, MusicColumn::ProjectCount});
    page.table->setDeleteHandler(nullptr);
    tabBar->addToolButton("add", "+");
}

bool ProductionView::acceptsUri(const std::string& value) {
    return value == productionUri(m_kind);
}

void ProductionView::reload() {
    try {
        SPDBConnection conn(*m_db);
        std::vector<std::shared_ptr<const ProductionRow>> rows;
        for (auto& entity : SPProduction::findAll(conn, m_kind)) {
            const size_t files = m_kind == SPProductionKind::Work ? 0 : entity.files(conn).size();
            const size_t projects = m_kind == SPProductionKind::Project ? 0 : entity.projects(conn).size();
            rows.push_back(std::make_shared<ProductionRow>(std::move(entity), files, projects));
        }
        m_pages.front()->source->setEntities(rows);
    } catch (const std::exception& error) {
        reportError(error);
    }
}

void ProductionView::edit(SPProduction entity, bool adding) {
    std::vector<platform::FormField> fields = {{"Name", entity.name, "", true, false}};
    if (!platform::showFormDialog(std::string(adding ? "New " : "Edit ") + singular(entity.kind()), fields))
        return;
    entity.name = fields[0].value;
    SPDBConnection conn(*m_db);
    entity.save(conn);
    refresh();
}

void ProductionView::manageFiles(const SPProduction& entity) {
    SPDBConnection conn(*m_db);
    for (;;) {
        const auto files = entity.files(conn);
        std::vector<std::string> choices = {"+ Add local file..."};
        for (const auto& file : files) choices.push_back(file.path);
        const int choice = platform::showChoiceDialog("Files", "Choose a file to unlink, or add one:", choices);
        if (choice < 0) break;
        if (choice == 0) {
            const std::string path = platform::showFileDialog("Choose local file", pattern(entity.kind()));
            if (path.empty()) continue;
            const std::string normalized = std::filesystem::u8path(path).lexically_normal().generic_u8string();
            conn.exec("SAVEPOINT production_add_file");
            try {
                SPFileRow file(normalized);
                if (!file.save(conn)) throw std::runtime_error(std::string("Could not save file: ") + sqlite3_errmsg(conn.handle()));
                entity.addFile(conn, file.id);
                conn.exec("RELEASE production_add_file");
            } catch (...) {
                conn.exec("ROLLBACK TO production_add_file");
                conn.exec("RELEASE production_add_file");
                throw;
            }
        } else {
            const auto& file = files.at(static_cast<size_t>(choice - 1));
            if (platform::showConfirmDialog("Unlink File", "Unlink this file? The file and its database entry will remain."))
                entity.removeFile(conn, file.id);
        }
        refresh();
    }
}

void ProductionView::manageProjects(const SPProduction& entity) {
    SPDBConnection conn(*m_db);
    for (;;) {
        const auto all = SPProduction::findAll(conn, SPProductionKind::Project);
        if (all.empty()) {
            throw std::runtime_error("Create a project before assigning this item.");
        }
        const auto assigned = entity.projects(conn);
        std::vector<std::string> choices;
        for (const auto& project : all)
            choices.push_back(std::string(contains(assigned, project.id) ? "[x] " : "[ ] ") + project.name);
        const int choice = platform::showChoiceDialog("Projects", "Choose a project to toggle its assignment:", choices);
        if (choice < 0) break;
        const auto& project = all.at(static_cast<size_t>(choice));
        if (contains(assigned, project.id))
            entity.removeFromProject(conn, project.id);
        else
            entity.addToProject(conn, project.id);
        refresh();
    }
}

void ProductionView::manageProjectItems(const SPProduction& project) {
    const std::vector<SPProductionKind> kinds = {SPProductionKind::Composition, SPProductionKind::Melody,
                                                SPProductionKind::Lyrics, SPProductionKind::Work};
    std::vector<std::string> names;
    for (auto kind : kinds) names.push_back(plural(kind));
    const int kindIndex = platform::showChoiceDialog("Project Items", "Choose a kind:", names);
    if (kindIndex < 0) return;
    SPDBConnection conn(*m_db);
    for (;;) {
        const auto entities = SPProduction::findAll(conn, kinds.at(static_cast<size_t>(kindIndex)));
        if (entities.empty())
            throw std::runtime_error("Create an item of this kind before assigning it.");
        std::vector<std::string> choices;
        for (const auto& entity : entities)
            choices.push_back(std::string(contains(entity.projects(conn), project.id) ? "[x] " : "[ ] ") + entity.name);
        const int choice = platform::showChoiceDialog("Project Items", "Choose an item to toggle its assignment:", choices);
        if (choice < 0) break;
        const auto& entity = entities.at(static_cast<size_t>(choice));
        if (contains(entity.projects(conn), project.id))
            entity.removeFromProject(conn, project.id);
        else
            entity.addToProject(conn, project.id);
    }
}

void ProductionView::contextMenu(Page& page, int row) {
    const auto selected = page.source->rowAs<ProductionRow>(row);
    if (!selected) return;
    const SPProduction entity = selected->entity;
    enum { Edit = 10900, Files, Assignments, Delete };
    platform::MenuItems menu = {{Edit, "Edit..."}};
    if (m_kind != SPProductionKind::Work) menu.push_back({Files, "Manage Files..."});
    menu.push_back({Assignments, m_kind == SPProductionKind::Project ? "Manage Project Items..." : "Manage Projects..."});
    menu.push_back({0, ""});
    menu.push_back({Delete, "Delete..."});
    switch (platform::showPopupMenu(menu)) {
    case Edit: edit(entity, false); break;
    case Files: manageFiles(entity); break;
    case Assignments:
        if (m_kind == SPProductionKind::Project) manageProjectItems(entity);
        else manageProjects(entity);
        break;
    case Delete:
        if (platform::showConfirmDialog("Delete", "Delete \"" + entity.name +
                "\"? Associated files and other entities will remain.")) {
            auto copy = entity;
            SPDBConnection conn(*m_db);
            copy.remove(conn);
            refresh();
        }
        break;
    default: break;
    }
}

void ProductionView::onActivate(Page& page, int row) {
    onContextMenu(page, row);
}

void ProductionView::onContextMenu(Page& page, int row) {
    try { contextMenu(page, row); }
    catch (const std::exception& error) { reportError(error); }
}

void ProductionView::onToolButton(const std::string& id) {
    if (id != "add") return;
    try { edit(SPProduction(m_kind), true); }
    catch (const std::exception& error) { reportError(error); }
}

} // namespace space::views

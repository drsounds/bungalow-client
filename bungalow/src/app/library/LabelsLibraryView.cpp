#include "app/library/LabelsLibraryView.h"

#include "SPTabBarElement.h"
#include "Database.h"
#include "PlatformUi.h"
#include "app/library/MusicEditActions.h"
#include "app/library/MusicEntityRepository.h"

namespace space {
namespace views {

LabelsLibraryView::LabelsLibraryView(SPElement *parent, Database *db) :
	MusicBrowseView(parent, db) {
	addPage("labels", "Labels", "bungalow:library:labels",
			{MusicColumn::Name, MusicColumn::ReleaseCount, MusicColumn::TrackCount});
	this->tabBar->addToolButton("add", "+");
}

bool LabelsLibraryView::acceptsUri(const std::string &uri) {
	return uri == "bungalow:library:labels";
}

void LabelsLibraryView::reload() {
	m_pages.front()->source->setEntities(MusicEntityRepository(*m_db).labels());
}

void LabelsLibraryView::onActivate(Page &page, int row) {
	open(libraryUri("label", page.source->rowAt(row)->id()));
}

void LabelsLibraryView::onContextMenu(Page &page, int row) {
	// Holding the entity keeps it alive when refresh() replaces the rows.
	const auto label = page.source->rowAt(row);
	enum { ID_OPEN = 10800, ID_EDIT, ID_DELETE };
	switch (platform::showPopupMenu({{ID_OPEN, "Open"},
					   {ID_EDIT, "Edit..."},
					   {0, ""},
					   {ID_DELETE, "Delete Label"}})) {
	case ID_OPEN:
		open(libraryUri("label", label->id()));
		break;
	case ID_EDIT:
		if (edit::label(*m_db, std::stoll(label->id())) != 0)
			refresh();
		break;
	case ID_DELETE:
		if (platform::showConfirmDialog("Confirm Delete", "Delete the label \"" + label->name() +
					"\"? Its releases stay in the library without a label.")) {
			m_db->deleteLabel(std::stoll(label->id()));
			refresh();
		}
		break;
	default:
		break;
	}
}

void LabelsLibraryView::onToolButton(const std::string &id) {
	if (id != "add")
		return;
	const int64_t labelId = edit::label(*m_db);
	if (labelId != 0)
		open(libraryUri("label", std::to_string(labelId))); // straight to the page
}

} // namespace views
} // namespace space

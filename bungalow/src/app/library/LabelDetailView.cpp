#include "app/library/LabelDetailView.h"

#include "SPTabBarElement.h"
#include "Database.h"
#include "PlatformUi.h"
#include "app/library/MusicEditActions.h"
#include "app/library/MusicEntityRepository.h"

namespace space {
namespace views {

LabelDetailView::LabelDetailView(SPElement *parent, Database *db) :
	MusicBrowseView(parent, db) {
	addPage("releases", "Releases", "",
			{MusicColumn::Name, MusicColumn::Artists, MusicColumn::Date, MusicColumn::TrackCount});
	addPage("tracks", "Tracks", "",
			{MusicColumn::Name, MusicColumn::Release, MusicColumn::Artists, MusicColumn::Saved});
	this->tabBar->addToolButton("edit", "Edit");
	this->tabBar->addToolButton("delete", "Delete");
}

bool LabelDetailView::acceptsUri(const std::string &uri) {
	const std::string key = libraryKey("label", uri);
	return !key.empty() && key.find_first_not_of("0123456789") == std::string::npos;
}

void LabelDetailView::navigate(const std::string &uri) {
	const std::string key = libraryKey("label", uri);
	m_labelId = key.empty() ? 0 : std::stoll(key);
	setTabBaseUri(libraryUri("label", key));
	// A stale id shows the "label not found" pages instead of failing.
	MusicBrowseView::navigate(uri);
}

void LabelDetailView::reload() {
	const MusicEntityRepository library(*m_db);
	const auto label = library.label(m_labelId);
	this->tabBar->getTabs().front()->name = label ? label->name() : "Label not found";

	m_pages[0]->source->setEntities(library.releasesForLabel(m_labelId));
	m_pages[1]->source->setEntities(library.tracksForLabel(m_labelId));
}

void LabelDetailView::onActivate(Page &page, int row) {
	if (page.id == "releases")
		open(libraryUri("release", page.source->rowAt(row)->id()));
	else
		playFrom(page, row);
}

void LabelDetailView::onContextMenu(Page &page, int row) {
	if (page.id == "tracks") {
		trackContextMenu(page, row, kTrackOpenRelease | kTrackOpenRecording);
		return;
	}
	enum { ID_OPEN = 10900 };
	if (platform::showPopupMenu({{ID_OPEN, "Go to Release"}}) == ID_OPEN)
		open(libraryUri("release", page.source->rowAt(row)->id()));
}

void LabelDetailView::onToolButton(const std::string &id) {
	Database::LabelRecord label = m_db->getLabel(m_labelId);
	if (label.id == 0)
		return;
	if (id == "edit") {
		if (edit::label(*m_db, m_labelId) != 0)
			refresh();
	} else if (id == "delete") {
		if (platform::showConfirmDialog("Confirm Delete", "Delete the label \"" + label.name +
					"\"? Its releases stay in the library without a label.")) {
			m_db->deleteLabel(m_labelId);
			open("bungalow:library:labels");
		}
	}
}

} // namespace views
} // namespace space

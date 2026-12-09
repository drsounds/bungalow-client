#pragma once

#include "SPTabBarViewElement.h"
#include "SPTableDataSource.h"

#include "search/SearchGrouping.h"
#include "search/SearchResult.h"

#include <memory>
#include <string>
#include <vector>

namespace space {
class SPTableElement;
class SPTextElement;
namespace search { class SearchManager; }

namespace app {

/// Table rows for SearchView: the results of every source, with what several
/// sources found of the same thing grouped into one row (search::groupResults),
/// ordered by EntityKind and shown by name, artists, release and source. A row
/// with several hits opens to list them.
class SearchResultsDataSource : public SPTableDataSource {
public:
    void setResults(const std::vector<search::SearchResult>& results) { m_groups = search::groupResults(results); }
    /// The row's group, or nullptr when out of range.
    const search::ResultGroup* groupAt(int row) const;
    /// The hit the row activates, or nullptr when out of range.
    const search::SearchResult* resultAt(int row) const;

    int getColumnCount() override { return 4; }
    /// The artists and the release are links to their pages.
    std::string getMarkupForCell(int column, int row) override;
    int getRowCount() override { return static_cast<int>(m_groups.size()); }
    std::string getTextForColumn(int column) override;
    std::string getTextForCell(int column, int row) override;
    std::string getRowUri(int row) override;
    bool isRowPlayable(int row) override;
    /// The portable references of the rows, so they can be dropped in a playlist.
    std::vector<std::string> getDragUris(const std::vector<int>& rows) override;
    bool supportsRowExpansion() override { return true; }
    bool isRowExpandable(int row) override;
    std::vector<Detail> getRowDetails(int row) override;

private:
    std::vector<search::ResultGroup> m_groups;
};

/// The unified search screen, bungalow:search:<query> (bungalow:search?q=<query>
/// also works). Queries every registered SearchProvider and lists the results
/// grouped by EntityKind and merged across sources. Double-clicking a result
/// plays it if the app can, otherwise navigates to it; double-clicking a hit
/// of an opened row does so for that hit. Right-click gives a menu, and rows
/// can be dragged into playlists.
class SearchView : public SPTabBarViewElement {
public:
    SearchView(SPElement* parent, search::SearchManager& searchManager);

    bool acceptsUri(const std::string& uri) override;
    void navigate(const std::string& uri) override;
    void setHash(const std::string& hash) override;
    std::string getType() override { return "searchview"; }

    /// The query of a search URI ("" for bungalow:search).
    static std::string queryFromUri(const std::string& uri);

private:
    void showResults();
    int onRowDblClicked(SPObject* sender, SPEventArgs* args);
    int onRowDetailDblClicked(SPObject* sender, SPEventArgs* args);
    int onRowRightClicked(SPObject* sender, SPEventArgs* args);
    /// Plays @p result if the app can, otherwise navigates to it.
    void activate(const search::SearchResult& result);

    search::SearchManager& m_searchManager;
    SearchResultsDataSource* m_results = nullptr;
    SPTextElement* m_heading = nullptr;
    SPTableElement* m_table = nullptr;
    std::string m_query;
    // Disarms the search manager's listener once the view is gone.
    std::shared_ptr<bool> m_alive = std::make_shared<bool>(true);
};

} // namespace app
} // namespace space

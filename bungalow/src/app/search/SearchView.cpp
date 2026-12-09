#include "app/search/SearchView.h"

#include "app/library/EntityLinks.h"
#include "datasource/MediaEntityDataSource.h"
#include "search/SearchManager.h"

#include "PlatformUi.h"
#include "SPApplicationContext.h"
#include "SPPlaybackEventArgs.h"
#include "SPSectionElement.h"
#include "SPTabBarElement.h"
#include "SPTabStackElement.h"
#include "SPTableElement.h"
#include "SPTextElement.h"
#include "SPWindowElement.h"

#include <cctype>

namespace space {
namespace app {
namespace {

const std::string kPrefix = "bungalow:search";

int hexValue(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

// application/x-www-form-urlencoded decoding, as for a ?q= parameter.
std::string formDecode(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '+') {
            out += ' ';
        } else if (s[i] == '%' && i + 2 < s.size() && hexValue(s[i + 1]) >= 0 && hexValue(s[i + 2]) >= 0) {
            out += static_cast<char>(hexValue(s[i + 1]) * 16 + hexValue(s[i + 2]));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

} // namespace

// ── SearchResultsDataSource ──────────────────────────────────────────────────

const search::ResultGroup* SearchResultsDataSource::groupAt(int row) const {
    if (row < 0 || row >= static_cast<int>(m_groups.size())) return nullptr;
    return &m_groups[row];
}

const search::SearchResult* SearchResultsDataSource::resultAt(int row) const {
    const search::ResultGroup* group = groupAt(row);
    return group ? &group->primary() : nullptr;
}

std::string SearchResultsDataSource::getTextForColumn(int column) {
    static const char* kColumns[] = {"Name", "Artists", "Release", "Source"};
    return column >= 0 && column < 4 ? kColumns[column] : "";
}

std::string SearchResultsDataSource::getTextForCell(int column, int row) {
    const search::ResultGroup* group = groupAt(row);
    if (!group) return "";
    switch (column) {
        case 0: return group->title;
        case 1: return group->artist;
        case 2: return group->release;
        case 3: return group->sources;
        default: return "";
    }
}

std::string SearchResultsDataSource::getMarkupForCell(int column, int row) {
    const search::ResultGroup* group = groupAt(row);
    if (!group) return "";
    if (column == 1) return entityLinksMarkup(links::creditLinks(group->artist));
    if (column == 2 && !group->release.empty() && !group->releaseUri.empty())
        return entityLinksMarkup({{group->release, group->releaseUri}});
    return "";
}

std::vector<std::string> SearchResultsDataSource::getDragUris(const std::vector<int>& rows) {
    std::vector<std::string> refs;
    for (const int row : rows) {
        const search::ResultGroup* group = groupAt(row);
        const std::string ref = group ? group->ref() : "";
        if (!ref.empty()) refs.push_back(ref);
    }
    return refs;
}

bool SearchResultsDataSource::isRowExpandable(int row) {
    const search::ResultGroup* group = groupAt(row);
    return group && group->merged();
}

std::vector<SPTableDataSource::Detail> SearchResultsDataSource::getRowDetails(int row) {
    std::vector<Detail> details;
    const search::ResultGroup* group = groupAt(row);
    if (!group) return details;
    for (const auto& hit : group->hits) {
        // The source is named at the right, as in the release view.
        details.push_back({hit.title, "", hit.uri, "", hit.source});
    }
    return details;
}

std::string SearchResultsDataSource::getRowUri(int row) {
    const search::SearchResult* result = resultAt(row);
    return result ? result->uri : "";
}

bool SearchResultsDataSource::isRowPlayable(int row) {
    const search::SearchResult* result = resultAt(row);
    return result && !result->uri.empty();
}

// ── SearchView ───────────────────────────────────────────────────────────────

SearchView::SearchView(SPElement* parent, search::SearchManager& searchManager)
    : SPTabBarViewElement(parent), m_searchManager(searchManager) {
    auto* section = new SPSectionElement(this->tabStack);
    section->setId("overview");
    section->setStringAttribute("title", "Search");
    section->setFlex(1);

    m_heading = new SPTextElement(section);
    m_heading->setInnerText("Search");
    m_heading->setHeight(28);
    section->appendChild(m_heading);

    m_results = new SearchResultsDataSource();
    m_table = new SPTableElement(section, m_results);
    m_table->fullView = true;
    m_table->setFlex(1);
    m_table->addEventListener("rowdblclicked", reinterpret_cast<SPCallback>(&SearchView::onRowDblClicked),
                              this, m_table);
    m_table->addEventListener("rowdetaildblclicked",
                              reinterpret_cast<SPCallback>(&SearchView::onRowDetailDblClicked), this, m_table);
    m_table->addEventListener("rowrightclicked", reinterpret_cast<SPCallback>(&SearchView::onRowRightClicked),
                              this, m_table);
    section->appendChild(m_table);

    this->tabStack->appendChild(section);
    this->tabBar->addTab("overview", "Search", kPrefix);
    this->tabStack->setTabId("overview");

    const std::weak_ptr<bool> alive = m_alive;
    m_searchManager.setChangedListener([this, alive] {
        if (!alive.expired() && !m_query.empty()) showResults();
    });
}

bool SearchView::acceptsUri(const std::string& uri) {
    if (uri.rfind(kPrefix, 0) != 0) return false;
    return uri.size() == kPrefix.size() || uri[kPrefix.size()] == ':' || uri[kPrefix.size()] == '?';
}

std::string SearchView::queryFromUri(const std::string& uri) {
    if (uri.rfind(kPrefix, 0) != 0 || uri.size() == kPrefix.size()) return "";
    const std::string rest = uri.substr(kPrefix.size());
    if (rest[0] == ':') return rest.substr(1);
    if (rest.rfind("?q=", 0) == 0) return formDecode(rest.substr(3));
    return "";
}

void SearchView::navigate(const std::string& uri) {
    m_query = queryFromUri(uri);
    showResults();
}

void SearchView::showResults() {
    const std::string query = m_query;
    auto results = m_searchManager.search(query);

    if (query.empty()) m_heading->setInnerText("Search");
    else if (results.empty()) m_heading->setInnerText("No results for: " + query);
    else m_heading->setInnerText("Results for: " + query);

    m_results->setResults(results);
    m_table->invalidate();
    this->pack();
}

void SearchView::setHash(const std::string& hash) {
    SPTabBarViewElement::setHash(hash.empty() ? "overview" : hash);
}

void SearchView::activate(const search::SearchResult& result) {
    if (result.uri.empty()) return;
    SPApplicationContext* context = SPApplicationContext::current();
    if (context && context->canPlayUri(result.uri)) {
        context->playItem(result.uri, result.title);
    } else if (SPWindowElement* window = getWindowElement()) {
        window->navigate(result.uri);
    }
}

int SearchView::onRowDblClicked(SPObject* /*sender*/, SPEventArgs* args) {
    auto* rowArgs = dynamic_cast<SPTableRowEventArgs*>(args);
    if (!rowArgs) return 0;
    if (const search::SearchResult* result = m_results->resultAt(rowArgs->getRow())) activate(*result);
    return 0;
}

int SearchView::onRowDetailDblClicked(SPObject* /*sender*/, SPEventArgs* args) {
    auto* rowArgs = dynamic_cast<SPTableRowEventArgs*>(args);
    if (!rowArgs) return 0;
    const search::ResultGroup* group = m_results->groupAt(rowArgs->getRow());
    const int hit = rowArgs->getDetail();
    if (group && hit >= 0 && hit < static_cast<int>(group->hits.size())) activate(group->hits[hit]);
    return 0;
}

int SearchView::onRowRightClicked(SPObject* /*sender*/, SPEventArgs* args) {
    auto* rowArgs = dynamic_cast<SPTableRowEventArgs*>(args);
    if (!rowArgs) return 0;
    // Copied: a late answer may search again while the menu is open.
    const search::ResultGroup* found = m_results->groupAt(rowArgs->getRow());
    if (!found) return 0;
    const search::ResultGroup group = *found;

    SPApplicationContext* context = SPApplicationContext::current();
    const auto verb = [context](const search::SearchResult& hit) {
        return context && context->canPlayUri(hit.uri) ? "Play" : "Open";
    };
    constexpr int kFirstHit = 10600;
    platform::MenuItems items;
    for (size_t i = 0; i < group.hits.size(); ++i) {
        const search::SearchResult& hit = group.hits[i];
        if (hit.uri.empty()) continue;
        // The first hit is what the row itself does.
        std::string label = verb(hit);
        if (group.merged()) label += " from " + hit.source;
        items.push_back({kFirstHit + static_cast<int>(i), label});
    }
    if (items.empty()) return 0;

    const int picked = platform::showPopupMenu(items);
    const int index = picked - kFirstHit;
    if (index >= 0 && index < static_cast<int>(group.hits.size())) activate(group.hits[index]);
    return 0;
}

} // namespace app
} // namespace space

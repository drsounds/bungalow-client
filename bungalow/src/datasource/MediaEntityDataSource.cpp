#include "datasource/MediaEntityDataSource.h"

#include "SPRichText.h"

namespace space {

std::string entityLinksMarkup(const std::vector<EntityLink>& links) {
    std::string markup;
    bool clickable = false;
    for (const auto& link : links) {
        if (!markup.empty()) markup += ", ";
        if (link.uri.empty()) {
            markup += SPRichText::escape(link.name);
        } else {
            markup += SPRichText::link(link.uri, link.name);
            clickable = true;
        }
    }
    return clickable ? markup : std::string();
}

std::string MediaEntityDataSource::getRowUri(int index) {
    // The table compares this against the current playable to highlight the
    // playing row, so rows answer with their playback URI.
    const auto media = mediaAt(index);
    return media ? media->playUri() : "";
}

int MediaEntityDataSource::getTrackIdForRow(int row) {
    const auto media = mediaAt(row);
    return media ? static_cast<int>(media->trackId()) : 0;
}

bool MediaEntityDataSource::isRowPlayable(int row) {
    const auto media = mediaAt(row);
    return media && (media->isPlayable() || playableElsewhere(*media));
}

bool MediaEntityDataSource::requestFor(const MediaEntity& media, service::PlayRequest& request) {
    if (!media.isResolvable()) return false;
    request.trackId = media.trackId();
    request.isrc    = media.isrc();
    request.title   = media.name();
    // A bare recording is named by its ISRC, which isn't a title to search for.
    if (request.title == request.isrc) request.title.clear();
    request.artist  = media.artistNames();
    return !request.isrc.empty() || !request.title.empty();
}

bool MediaEntityDataSource::playableElsewhere(const MediaEntity& media) const {
    // Rows with a local file never need asking.
    if (!media.playUri().empty()) return false;
    auto resolver = m_availability.lock();
    service::PlayRequest request;
    if (!resolver || !requestFor(media, request)) return false;
    return resolver->availabilityFor(request).playable();
}

bool MediaEntityDataSource::isRowExpandable(int row) {
    const auto media = mediaAt(row);
    service::PlayRequest request;
    return media && !m_availability.expired() && requestFor(*media, request);
}

namespace {

std::string versionLabel(const service::ResolvedVersion& version) {
    std::string text = version.serviceName;
    if (!version.title.empty()) {
        text += " \xE2\x80\x94 " + version.title;   // em dash
        if (!version.artist.empty()) text += " (" + version.artist + ")";
    }
    text += version.byIsrc ? "  \xC2\xB7  matched by ISRC" : "  \xC2\xB7  matched by title and artist";
    return text;
}

bool isLocalFileUri(const std::string& uri) { return uri.rfind("file://", 0) == 0; }

} // namespace

std::vector<SPTableDataSource::Detail> MediaEntityDataSource::getRowDetails(int row) {
    std::vector<Detail> details;
    const auto media = mediaAt(row);
    auto resolver = m_availability.lock();
    service::PlayRequest request;
    if (!media || !resolver || !requestFor(*media, request)) return details;

    const service::TrackAvailability availability = resolver->availabilityFor(request);
    if (!availability.resolved) {
        details.push_back({"Looking for this track on your services\xE2\x80\xA6", "", "", ""});   // ellipsis
        return details;
    }
    // The row's own file counts as the local version even when the lookup missed it.
    if (!availability.local && isLocalFileUri(media->playUri()))
        details.push_back({"Local Files  \xC2\xB7  this file", "icons/MusicFile.svg", media->playUri(), ""});
    for (const auto& version : availability.versions)
        details.push_back({versionLabel(version),
                           version.iconPath,
                           version.uri, version.serviceId});
    if (details.empty())
        details.push_back({"Not found on any installed service", "", "", ""});
    return details;
}

std::vector<std::string> MediaEntityDataSource::getRowBadges(int row) {
    std::vector<std::string> badges;
    const auto media = mediaAt(row);
    auto resolver = m_availability.lock();
    service::PlayRequest request;
    if (!media || !resolver || !requestFor(*media, request)) return badges;

    // A row with its own file doesn't ask the services (some are online) until it is opened.
    // Only a file:// URI is a local file; the music-file icon means exactly that.
    if (isLocalFileUri(media->playUri())) {
        badges.push_back("icons/MusicFile.svg");
        return badges;
    }
    // The only badge is the music-file icon, for a row matched with a local file.
    // Streaming services are listed in the row's opened area, not as badges.
    for (const auto& version : resolver->availabilityFor(request).versions)
        if (version.local && !version.iconPath.empty()) {
            badges.push_back(version.iconPath);
            break;
        }
    return badges;
}

void MediaEntityDataSource::rowExpanded(int row) {
    // Asking starts the lookup, so the lines are there when the area is drawn.
    getRowDetails(row);
}

std::vector<PlayQueueEntry> MediaEntityDataSource::buildQueueEntries() const {
    std::vector<PlayQueueEntry> entries;
    const int count = nodeCount();
    entries.reserve(static_cast<std::size_t>(count));
    for (int row = 0; row < count; ++row) {
        const auto media = mediaAt(row);
        if (!media) continue;
        PlayQueueEntry e;
        e.displayTitle  = media->name();
        e.displayArtist = media->artistNames();
        e.artistMarkup  = entityLinksMarkup(media->artistLinks());
        e.uri           = media->playUri();
        e.playable      = (media->isPlayable() && !e.uri.empty()) || playableElsewhere(*media);
        e.isrc          = media->isrc();
        e.trackId       = media->trackId();
        entries.push_back(std::move(e));
    }
    return entries;
}

} // namespace space

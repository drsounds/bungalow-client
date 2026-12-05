#pragma once

#include "service/HttpClient.h"
#include "service/MusicCatalogueService.h"

#include <chrono>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace space {
namespace app {
namespace musicbrainz {

/// The MusicBrainz catalogue, over its public web service
/// (https://musicbrainz.org/doc/MusicBrainz_API). Catalogue ids are MBIDs.
///
/// MusicBrainz asks for a descriptive User-Agent with a way to contact the
/// operator, and allows anonymous clients about one request a second; calls
/// wait as needed to honour that. Every call blocks on the network. Safe to
/// call from several threads.
class MusicBrainzService : public service::MusicCatalogueService {
public:
    static constexpr const char* kId = "musicbrainz";

    /// Performs one GET; replaceable for tests.
    using Transport = std::function<service::HttpResponse(const std::string& url,
                                                          const std::string& userAgent)>;

    /// @p contact is a URL or e-mail address for the User-Agent; may be empty.
    explicit MusicBrainzService(const std::string& contact = {}, Transport transport = {},
                                std::chrono::milliseconds minInterval = std::chrono::milliseconds(1000));

    std::string getId() const override { return kId; }
    std::string getName() const override { return "MusicBrainz"; }

    void setContact(const std::string& contact);

    std::vector<Artist>    searchArtists(const std::string& query) override;
    std::vector<Release>   searchReleases(const std::string& query) override;
    std::vector<Recording> searchRecordings(const std::string& query) override;

    std::optional<Artist>    getArtistByIsni(const std::string& isni) override;
    std::optional<Release>   getReleaseByUpc(const std::string& upc) override;
    std::optional<Recording> getRecordingByIsrc(const std::string& isrc) override;

    std::vector<Release> browseReleasesByArtist(const std::string& artistId, int offset, int limit) override;
    std::vector<Recording> browseRecordingsByRelease(const std::string& releaseId, int offset,
                                                     int limit) override;

private:
    /// The body of GET /ws/2/<path> as JSON text, or nullopt when MusicBrainz
    /// has nothing there (or rejects the request as malformed). Throws
    /// std::runtime_error when it can't be asked.
    std::optional<std::string> get(const std::string& path);

    Transport m_transport;
    const std::chrono::milliseconds m_minInterval;

    std::mutex m_throttle; // spaces the requests out; held while waiting
    std::chrono::steady_clock::time_point m_nextRequest;

    std::mutex m_agentMutex; // separate, so setContact() never waits for a request
    std::string m_userAgent;
};

} // namespace musicbrainz
} // namespace app
} // namespace space

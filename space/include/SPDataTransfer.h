#ifndef SPDATATRANSFER_H
#define SPDATATRANSFER_H

#include "SPContentPolicy.h"

#include <string>
#include <vector>

namespace space {

/**
 * SPDataTransfer — what moves between places: the URIs of entities.
 *
 * One abstraction for both ways data leaves or enters the application: a drag
 * (SPDragData adds where it started) and the clipboard
 * (SPGraphicsContext::setClipboard / getClipboard). The OS layers carry it as
 * plain text, one URI per line, so other applications can take it and links
 * copied from a browser can be pasted.
 */
struct SPDataTransfer {
    std::vector<std::string> uris;

    bool empty() const { return uris.empty(); }

    /** The URIs as text, one per line. */
    std::string toText() const {
        std::string text;
        for (const auto& uri : uris) {
            if (!text.empty()) text += "\n";
            text += uri;
        }
        return text;
    }

    /**
     * Reads text of the toText() form: any line ending, blank lines and
     * surrounding blanks dropped. This is how text from other applications
     * comes in, so peer-to-peer file-sharing links (magnet:, ed2k:, .torrent
     * files, ...) are dropped as well, and reported (see SPContentPolicy.h).
     */
    static SPDataTransfer fromText(const std::string& text) {
        SPDataTransfer data;
        std::string line;
        auto flush = [&] {
            const auto first = line.find_first_not_of(" \t");
            if (first != std::string::npos) {
                const auto last = line.find_last_not_of(" \t");
                data.uris.push_back(line.substr(first, last - first + 1));
            }
            line.clear();
        };
        for (char c : text) {
            if (c == '\n' || c == '\r') flush();
            else line += c;
        }
        flush();
        data.uris = policy::filterIncoming(data.uris);
        return data;
    }
};

} // namespace space
#endif // SPDATATRANSFER_H

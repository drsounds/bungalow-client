#include "playlist/Xspf.h"

#include "playlist/PlaylistPolicy.h"

#include <expat.h>

#include <cstdlib>
#include <cstring>
#include <vector>

namespace space {
namespace playlist {
namespace xspf {
namespace {

std::string escape(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (char c : text) {
        switch (c) {
        case '&':  out += "&amp;"; break;
        case '<':  out += "&lt;"; break;
        case '>':  out += "&gt;"; break;
        case '"':  out += "&quot;"; break;
        case '\r': out += "&#13;"; break;
        default:   out += c; break;
        }
    }
    return out;
}

void element(std::string& out, const char* indent, const char* name, const std::string& value) {
    if (value.empty()) return;
    out += indent;
    out += '<';
    out += name;
    out += '>';
    out += escape(value);
    out += "</";
    out += name;
    out += ">\n";
}

// The local name of an element: expat reports "namespace-uri|name".
std::string localName(const XML_Char* name) {
    const char* bar = std::strrchr(name, '|');
    return bar ? bar + 1 : name;
}

struct Reader {
    std::vector<std::string> path;   // open elements, local names
    std::string text;
    Playlist playlist;
    PlaylistItem item;
    bool sawPlaylist = false;

    // Where we are: directly in the playlist, or in a track.
    bool inPlaylist() const { return path.size() == 2 && path[0] == "playlist"; }
    bool inTrack() const {
        return path.size() == 4 && path[0] == "playlist" && path[1] == "trackList" && path[2] == "track";
    }

    static void XMLCALL start(void* data, const XML_Char* name, const XML_Char**) {
        auto* r = static_cast<Reader*>(data);
        r->path.push_back(localName(name));
        r->text.clear();
        if (r->path.size() == 1 && r->path[0] == "playlist") r->sawPlaylist = true;
        if (r->path.size() == 3 && r->path[1] == "trackList" && r->path[2] == "track") r->item = PlaylistItem();
    }

    static void XMLCALL end(void* data, const XML_Char*) {
        auto* r = static_cast<Reader*>(data);
        const std::string& leaf = r->path.back();
        if (r->inPlaylist()) {
            if (leaf == "title") r->playlist.name = r->text;
            else if (leaf == "creator") r->playlist.owner = r->text;
            else if (leaf == "annotation") r->playlist.description = r->text;
        } else if (r->inTrack()) {
            if (leaf == "location") r->item.uri = trim(r->text);
            else if (leaf == "title") r->item.title = r->text;
            else if (leaf == "creator") r->item.creator = r->text;
            else if (leaf == "duration") r->item.durationMs = std::strtoll(r->text.c_str(), nullptr, 10);
        } else if (r->path.size() == 3 && leaf == "track" && !r->item.uri.empty()) {
            r->playlist.items.push_back(r->item);
        }
        r->path.pop_back();
        r->text.clear();
    }

    static void XMLCALL characters(void* data, const XML_Char* s, int len) {
        static_cast<Reader*>(data)->text.append(s, static_cast<size_t>(len));
    }

    static std::string trim(const std::string& s) {
        const size_t begin = s.find_first_not_of(" \t\r\n");
        if (begin == std::string::npos) return {};
        return s.substr(begin, s.find_last_not_of(" \t\r\n") - begin + 1);
    }
};

} // namespace

std::string write(const Playlist& given) {
    // Only references and metadata leave: checkChanges() keeps anything else
    // out, and this keeps it out of a repository whatever got in.
    Playlist playlist = given;
    policy::sanitize(playlist);
    std::string out = "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                      "<playlist version=\"1\" xmlns=\"http://xspf.org/ns/0/\">\n";
    element(out, "  ", "title", playlist.name);
    element(out, "  ", "creator", playlist.owner);
    element(out, "  ", "annotation", playlist.description);
    if (playlist.items.empty()) {
        out += "  <trackList/>\n";
    } else {
        out += "  <trackList>\n";
        for (const auto& item : playlist.items) {
            out += "    <track>\n";
            element(out, "      ", "location", item.uri);
            element(out, "      ", "title", item.title);
            element(out, "      ", "creator", item.creator);
            if (item.durationMs > 0) element(out, "      ", "duration", std::to_string(item.durationMs));
            out += "    </track>\n";
        }
        out += "  </trackList>\n";
    }
    out += "</playlist>\n";
    return out;
}

std::optional<Playlist> read(const std::string& xml, std::string* error) {
    Reader reader;
    XML_Parser parser = XML_ParserCreateNS("UTF-8", '|');
    if (!parser) {
        if (error) *error = "out of memory";
        return std::nullopt;
    }
    XML_SetUserData(parser, &reader);
    XML_SetElementHandler(parser, &Reader::start, &Reader::end);
    XML_SetCharacterDataHandler(parser, &Reader::characters);
    const bool ok = XML_Parse(parser, xml.data(), static_cast<int>(xml.size()), XML_TRUE) == XML_STATUS_OK;
    if (!ok && error)
        *error = std::string(XML_ErrorString(XML_GetErrorCode(parser))) + " at line " +
                 std::to_string(XML_GetCurrentLineNumber(parser));
    XML_ParserFree(parser);
    if (!ok) return std::nullopt;
    if (!reader.sawPlaylist) {
        if (error) *error = "not an XSPF playlist";
        return std::nullopt;
    }
    // Someone else's repository may hold anything; keep what can be shared.
    policy::sanitize(reader.playlist);
    return reader.playlist;
}

} // namespace xspf
} // namespace playlist
} // namespace space

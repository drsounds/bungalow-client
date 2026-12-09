#pragma once

#include "datasource/Node.h"

#include <cctype>
#include <string>
#include <vector>

namespace space {
namespace links {

/// Percent-encodes everything but the RFC 3986 unreserved characters (RFC-0002 §4.1).
inline std::string percentEncode(const std::string& text) {
    static const char* const kHex = "0123456789ABCDEF";
    std::string out;
    for (char raw : text) {
        const auto c = static_cast<unsigned char>(raw);
        if (std::isalnum(c) || c == '-' || c == '.' || c == '_' || c == '~') {
            out += raw;
        } else {
            out += '%';
            out += kHex[c >> 4];
            out += kHex[c & 15];
        }
    }
    return out;
}

inline std::string percentDecode(const std::string& text) {
    const auto hex = [](char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    std::string out;
    for (size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '%' && i + 2 < text.size() && hex(text[i + 1]) >= 0 && hex(text[i + 2]) >= 0) {
            out += static_cast<char>(hex(text[i + 1]) * 16 + hex(text[i + 2]));
            i += 2;
        } else {
            out += text[i];
        }
    }
    return out;
}

/// The page of an artist: by ISNI (or the library's own key) when known, else by name.
/// "" when there is neither.
inline std::string artistUri(const std::string& isni, const std::string& name) {
    if (!isni.empty()) return "musik:isni:" + isni;
    if (!name.empty()) return "musik:artist:" + percentEncode(name);
    return "";
}

/// The page of a release, by its UPC (or the library's own key). "" without one.
inline std::string releaseUri(const std::string& upc) {
    return upc.empty() ? "" : "musik:upc:" + upc;
}

/// The names of a credit such as "A, B & C feat. D", in order, as written.
inline std::vector<std::string> splitCredit(const std::string& credit) {
    static const char* const kSeparators[] = {", ", " & ", " and ", " feat. ", " feat ", " featuring ",
                                              " ft. ", " ft ", " x ", " with ", "; ", " / ", " + "};
    std::vector<std::string> names;
    std::string rest = credit;
    while (!rest.empty()) {
        size_t at = std::string::npos;
        size_t length = 0;
        for (const char* separator : kSeparators) {
            std::string lowered = rest;
            for (char& c : lowered) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            const size_t found = lowered.find(separator);
            if (found != std::string::npos && found < at) {
                at = found;
                length = std::string(separator).size();
            }
        }
        const std::string name = rest.substr(0, at);
        const auto first = name.find_first_not_of(" \t");
        if (first != std::string::npos)
            names.push_back(name.substr(first, name.find_last_not_of(" \t") - first + 1));
        if (at == std::string::npos) break;
        rest = rest.substr(at + length);
    }
    return names;
}

/// One link per artist of @p credit, each to the artist's page by name.
inline std::vector<EntityLink> creditLinks(const std::string& credit) {
    std::vector<EntityLink> result;
    for (const auto& name : splitCredit(credit)) result.push_back({name, artistUri("", name)});
    return result;
}

} // namespace links
} // namespace space

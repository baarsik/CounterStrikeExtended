#pragma once

#include <cstddef>
#include <string>
#include <string_view>

namespace cse::browser {
// Native popup windows one embedded browser may have open at a time, including popups opened by its popups.
constexpr std::size_t MaximumLivePopups = 4;

inline bool MayOpenPopup(std::size_t livePopups) {
    return livePopups < MaximumLivePopups;
}

// Host of a canonical file URL. Empty for local paths ("file:///...") and for every other scheme.
inline std::string_view FileUrlHost(std::string_view canonicalUrl) {
    constexpr std::string_view FilePrefix = "file://";
    if (canonicalUrl.substr(0, FilePrefix.size()) != FilePrefix) {
        return {};
    }
    canonicalUrl.remove_prefix(FilePrefix.size());
    return canonicalUrl.substr(0, canonicalUrl.find_first_of("/?#"));
}

// A file URL with a host opens a network share on Windows and offers the user's credentials to that host. Pages may
// only reach the share that the game itself opened, which is where a game installed on a network share lives.
inline bool MayLoadUrl(std::string_view canonicalUrl, std::string_view gameFileHost) {
    const std::string_view host = FileUrlHost(canonicalUrl);
    return host.empty() || host == gameFileHost;
}

// Native popup windows have no address bar, so the caption starts with the origin that chose the rest of it.
inline std::string PopupWindowTitle(std::string_view host, std::string_view title) {
    constexpr std::string_view HostlessOrigin = "CounterStrikeExtended";
    constexpr std::string_view Separator = " - ";
    std::string result(host.empty() ? HostlessOrigin : host);
    if (!title.empty()) {
        result += Separator;
        result += title;
    }
    return result;
}
}

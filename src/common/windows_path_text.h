#pragma once

// Conversions between Windows paths and the char strings the engine works with.
//
// The engine opens files through the ANSI functions, so a folder such as
// "C:\Users\Łukasz" is out of its reach when the system's code page lacks a
// character. The short (8.3) name of the same folder is then used instead.

#include <string>
#include <windows.h>

namespace cse {
namespace windows_path {

// Converts without replacing characters. Returns false when the code page lacks one.
inline bool ConvertExactly(const std::wstring& text, UINT codePage, std::string& converted) {
    converted.clear();
    if (text.empty()) {
        return true;
    }
    const bool utf8 = codePage == CP_UTF8 || (codePage == CP_ACP && GetACP() == CP_UTF8);
    const DWORD flags = utf8 ? WC_ERR_INVALID_CHARS : WC_NO_BEST_FIT_CHARS;
    BOOL replaced = FALSE;
    BOOL* const reportReplaced = utf8 ? nullptr : &replaced;
    const int length = static_cast<int>(text.size());
    const int bytes = WideCharToMultiByte(codePage, flags, text.c_str(), length, nullptr, 0, nullptr, reportReplaced);
    if (bytes <= 0 || replaced) {
        return false;
    }
    converted.resize(static_cast<std::size_t>(bytes));
    return WideCharToMultiByte(codePage, flags, text.c_str(), length, &converted[0], bytes, nullptr, nullptr) == bytes;
}

inline std::wstring FromCodePage(const std::string& text, UINT codePage) {
    const int bytes = static_cast<int>(text.size());
    // One byte is never more than one UTF-16 unit, but a character can take several bytes.
    std::wstring wide(text.size(), L'\0');
    const int length = text.empty() ? 0 : MultiByteToWideChar(codePage, 0, text.c_str(), bytes, &wide[0], bytes);
    wide.resize(static_cast<std::size_t>(length));
    return wide;
}

// The path for the ANSI functions, or an empty string when an existing path has
// neither an exact spelling nor a short name.
inline std::string AnsiPath(const std::wstring& path) {
    std::string converted;
    if (ConvertExactly(path, CP_ACP, converted)) {
        return converted;
    }
    const DWORD capacity = GetShortPathNameW(path.c_str(), nullptr, 0);
    if (capacity == 0) {
        return std::string();
    }
    std::wstring shortPath(capacity, L'\0');
    const DWORD length = GetShortPathNameW(path.c_str(), &shortPath[0], capacity);
    if (length == 0 || length >= capacity) {
        return std::string();
    }
    shortPath.resize(length);
    return ConvertExactly(shortPath, CP_ACP, converted) ? converted : std::string();
}

} // namespace windows_path
} // namespace cse

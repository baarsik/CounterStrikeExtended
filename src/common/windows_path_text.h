#pragma once

// Conversions between Windows paths and the char strings the engine works with.
//
// The engine opens files through the ANSI functions, so a folder such as
// "C:\Users\Łukasz" is out of its reach when the system's code page lacks a
// character. The short (8.3) name of the same folder is then used instead.
//
// The engine also makes paths lowercase and looks for separators byte by byte, which
// breaks characters whose second byte has the value of a capital letter or a backslash,
// as many have in code page 932. Such paths need the short name too.

#include <algorithm>
#include <string>
#include <windows.h>

namespace cse {
namespace windows_path {

// Whether the engine changes this value or takes it for a separator.
constexpr bool IsSpecialToEngine(unsigned value) {
    return (value >= 'A' && value <= 'Z') || value == '\\' || value == '/';
}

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

// Whether no special byte is a part of another character.
inline bool IsSafeByByte(const std::wstring& text, const std::string& converted) {
    const auto characters = std::count_if(text.begin(), text.end(), [](wchar_t character) {
        return IsSpecialToEngine(character);
    });
    const auto bytes = std::count_if(converted.begin(), converted.end(), [](char byte) {
        return IsSpecialToEngine(static_cast<unsigned char>(byte));
    });
    return characters == bytes;
}

inline bool ConvertForEngine(const std::wstring& path, UINT codePage, std::string& converted) {
    return ConvertExactly(path, codePage, converted) && IsSafeByByte(path, converted);
}

// The path for the engine, or an empty string when an existing path has neither a
// usable spelling nor a short name.
inline std::string AnsiPath(const std::wstring& path) {
    std::string converted;
    if (ConvertForEngine(path, CP_ACP, converted)) {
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
    return ConvertForEngine(shortPath, CP_ACP, converted) ? converted : std::string();
}

} // namespace windows_path
} // namespace cse

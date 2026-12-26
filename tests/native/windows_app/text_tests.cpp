#include "command_line.h"
#include "file_list.h"
#include "steam_status.h"
#include "test_support.h"
#include "windows_text.h"

#include "../../../src/common/windows_path_text.h"

#include <windows.h>

#include <shellapi.h>

using namespace cse::game_app;
namespace fs = std::filesystem;

namespace {

constexpr char Hash[] = "c1774722e0ee7f5aa907488a7bcafc8080f080ab193043992f2de8398ea0f323";

void TestQuoting() {
    for (const wchar_t* argument : {L"", L"plain", L"a b", L"C:\\Games\\", L"C:\\My Games\\", L"say \"hi\"", L"\\\\\"x",
             L"tab\there", L"Łódź"}) {
        const std::wstring line = L"program " + QuoteArgument(argument) + L" end";
        int count = 0;
        wchar_t** const values = CommandLineToArgvW(line.c_str(), &count);
        Require(count == 3 && std::wstring(values[1]) == argument && std::wstring(values[2]) == L"end",
            "a quoted argument survives");
        LocalFree(values);
    }
    Require(Wide(Utf8(L"Łódź ęą")) == L"Łódź ęą" && Wide("").empty() && Utf8(L"").empty(), "UTF-8 round trip");
    Require(!SystemMessage(ERROR_ACCESS_DENIED).empty() && !SystemMessage(0xdeadbeef).empty(), "error texts");
}

void TestCommandLine() {
    struct Expected {
        const wchar_t* line;
        const char* option;
        std::vector<std::string> arguments;
        const wchar_t* tail;
    };
    const Expected cases[] = {
        {L"app.exe", "", {}, L""},
        {L"\"C:\\My Games\\app.exe\"", "", {}, L""},
        {L"\"C:\\My Games\\app.exe\"  +connect \"a b\" -w 5 ", "", {"+connect", "a b", "-w", "5"},
            L"+connect \"a b\" -w 5 "},
        {L"app.exe --cse-import-again", ImportAgainOption, {}, L""},
        {L"\"a b\" --cse-import-again +map \"x y\"", ImportAgainOption, {"+map", "x y"}, L"+map \"x y\""},
        {L"\"a b\" --cse-steam-status -game valve", SteamStatusOption, {"-game", "valve"}, L"-game valve"},
        {L"app.exe +x --cse-import-again", "", {"+x", "--cse-import-again"}, L"+x --cse-import-again"},
        {L"app.exe \"unfinished text", "", {"unfinished text"}, L"\"unfinished text"},
    };
    for (const Expected& expected : cases) {
        const CommandLine line = ReadCommandLine(expected.line);
        Require(line.option == expected.option && line.arguments == expected.arguments
            && std::wstring(line.tail) == expected.tail, Utf8(expected.line).c_str());
    }
}

void TestFileList() {
    const FileList list{{{"version", "202612.2"}, {"source", u8"D:\\Gry\\Łódź"}},
        {{"a/b c.txt", 5, -100, Hash}, {u8"ż.txt", 0, 1794094389990832300, Hash}}};
    const std::string text = FormatFileList(list);
    FileList parsed;
    Require(ParseFileList(text, parsed) && parsed.properties == list.properties && parsed.files.size() == 2,
        "a list is read back");
    Require(parsed.files[1].path == u8"ż.txt" && parsed.files[1].modifiedNanoseconds == 1794094389990832300
        && parsed.files[0].size == 5 && parsed.files[0].sha256 == Hash, "all fields are read back");
    Require(parsed.Property("version") == "202612.2" && parsed.Property("none").empty(), "properties");

    for (std::size_t length = 0; length < text.size(); ++length) {
        FileList partial;
        Require(!ParseFileList(text.substr(0, length), partial), "a cut list is refused");
    }
    const std::string start = "cse-file-list 1\nfiles\t1\n" + std::string(Hash);
    FileList accepted;
    Require(ParseFileList(start + "\t1\t2\ta/b\n", accepted), "a small list");
    for (const char* entry : {"\t1\t2\t../b\n", "\t1\t2\ta/../../b\n", "\t1\t2\t/b\n", "\t1\t2\tC:/b\n", "\t1\t2\ta\\b\n",
             "\t1\t2\ta/\n", "\t1\t2\t\n", "\t1\t2\t./a\n", "\t-1\t2\ta\n", "\t1x\t2\ta\n", "\t1\t\ta\n", "\t1\ta\n",
             "0\t1\t2\ta\n", "\t1\t2\ta\n\n", "\t1\t2\ta:stream\n"}) {
        FileList refused;
        Require(!ParseFileList(start + entry, refused), entry);
    }
    for (const char* other : {"", "{\"schema\":1}", "cse-file-list 2\nfiles\t0\n", "cse-file-list 1\nfiles\t0\n"}) {
        FileList refused;
        Require(!ParseFileList(other, refused), "not a list");
    }
}

void TestAnsiPath(const fs::path& root) {
    Require(cse::windows_path::AnsiPath(L"C:\\Games\\x") == "C:\\Games\\x", "plain paths stay");
    std::string converted;
    Require(!cse::windows_path::ConvertExactly(L"\u30b2\u30fc\u30e0", 1252, converted), "missing letters are noticed");
    Require(cse::windows_path::ConvertExactly(L"\u30b2", CP_UTF8, converted) && converted == u8"\u30b2", "UTF-8");
    constexpr UINT Japanese = 932;
    Require(cse::windows_path::ConvertExactly(L"C:\\\u30b2\\x", Japanese, converted) && converted.size() == 7
        && cse::windows_path::FromCodePage(converted, Japanese) == L"C:\\\u30b2\\x", "two bytes per letter");
    // The second bytes have the values of a bracket and of no ASCII character.
    Require(cse::windows_path::ConvertForEngine(L"C:\\\u30fc\u30e0\\Games", Japanese, converted), "harmless bytes");
    // The second bytes have the values of a backslash and of a capital A.
    for (const wchar_t* unsafe : {L"C:\\\u30bd\\x", L"C:\\\u30a2\\x"}) {
        Require(cse::windows_path::ConvertExactly(unsafe, Japanese, converted)
            && !cse::windows_path::ConvertForEngine(unsafe, Japanese, converted), "a special second byte");
        Require(cse::windows_path::ConvertForEngine(unsafe, CP_UTF8, converted), "UTF-8 has no such bytes");
    }
    Require(cse::windows_path::FromCodePage(u8"\u30b2 \u0142", CP_UTF8) == L"\u30b2 \u0142"
        && cse::windows_path::FromCodePage("", CP_ACP).empty(), "UTF-8 back to UTF-16");
    const auto folder = root / L"\u30b2\u30fc\u30e0";
    fs::create_directories(folder);
    const std::string path = cse::windows_path::AnsiPath(folder.wstring());
    // Volumes without short names have no spelling for this folder.
    Require(path.empty() || GetFileAttributesA(path.c_str()) != INVALID_FILE_ATTRIBUTES, "the ANSI path works");
    std::printf("short names on this volume: %s\n", path.empty() ? "no" : "yes");
}

} // namespace

int main(int, char** argv) {
    TestQuoting();
    TestCommandLine();
    TestFileList();
    TestAnsiPath(PrepareRoot(argv[1]));
    std::puts("PASS: text");
}

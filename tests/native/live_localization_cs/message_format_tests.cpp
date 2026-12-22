#include <cassert>
#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "legacy_text_encoding.h"
#include "legacy_wide_format.h"
#include "parsemsg.h"
#if __has_include("message_format.h")
#include "message_format.h"
#endif

#define _snwprintf CseLegacySnwprintf
#define ARRAYSIZE(array) (sizeof(array) / sizeof((array)[0]))

#include "strings.inc"
#include "table.inc"

namespace vgui2 {

struct Localize {
    wchar_t* Find(const char* name) {
        const auto found = tokens.find(name);
        return found == tokens.end() ? nullptr : const_cast<wchar_t*>(found->second.c_str());
    }
    void ConvertANSIToUnicode(const char* text, wchar_t* output, int bytes) {
        cse::legacy_text::Utf8ToWideCells(text, output, bytes);
    }
    void ConvertUnicodeToANSI(const wchar_t* text, char* output, int bytes) {
        cse::legacy_text::WideCellsToUtf8(text, output, bytes);
    }
    void ConstructString(wchar_t* output, int bytes, wchar_t* format, int count, ...) {
        va_list arguments;
        va_start(arguments, count);
        ConstructStringFromArgs(output, bytes, format, count, arguments);
        va_end(arguments);
    }
};
Localize* localize() {
    static Localize instance;
    return &instance;
}

}

constexpr int MAX_PLAYERS = 64;
constexpr int MAX_LINES = 5;
constexpr int MAX_CHARS_PER_LINE = 256;
constexpr int HUD_ACTIVE = 1;
constexpr int ChatWindowHistoryLines = 100;
struct Viewport {
    bool AllowedToPrintText() {
        return true;
    }
} *gViewPortInterface = nullptr;
struct PlayerInfo {
    const char* name;
    unsigned long long m_nSteamID;
} g_PlayerInfoList[MAX_PLAYERS + 1]{};
enum EFriendRelationship {
    k_EFriendRelationshipBlocked, k_EFriendRelationshipIgnored, k_EFriendRelationshipIgnoredFriend
};
struct CSteamID {
    explicit CSteamID(unsigned long long) {}
};
struct Friends {
    EFriendRelationship GetFriendRelationship(CSteamID) {
        return k_EFriendRelationshipBlocked;
    }
};
Friends* SteamFriends() {
    return nullptr;
}
std::string playedSentence;
std::string playedSound;
struct Engine {
    void pfnGetPlayerInfo(int, PlayerInfo*) {}
    void pfnPlaySoundVoiceByName(char* name, float, int) {
        playedSentence = name;
    }
    void pfnPlaySoundByNameAtPitch(char* name, float, int) {
        playedSound = name;
    }
} gEngfuncs;
struct Cvar {
    float value;
};
struct {
    float m_flTime = 0;
} gHUD;
#include "client_types.inc"

std::wstring shown;
struct SayTextLine {
    void SetText(wchar_t* text, int) {
        shown = text;
    }
    void SetSource(const std::shared_ptr<ChatSource>&) {}
    void AddToChatWindow() const {}
    wchar_t* GetText() {
        static wchar_t empty[1]{};
        return empty;
    }
} g_sayTextLine[MAX_LINES + 1];
std::weak_ptr<ChatSource> g_lastChatSource;
std::deque<std::shared_ptr<ChatSource>> g_chatWindowSources;
float flScrollTime = 0;
int Y_START = 0;
int ScrollTextUp() {
    return 1;
}
struct CHudSayText {
    Cvar time{5};
    Cvar* m_HUD_saytext_time = &time;
    int m_iFlags = 0;
    int GetTextPrintY() {
        return 0;
    }
    void EnsureTextFitsInOneLineAndWrapIfHaveTo(int) {}
    void FindAudMessage(const char*, int, int);
    void SayTextPrint(const char*, int, int, char*, char*, char*, char*);
    int MsgFunc_SayText(const char*, int, void*);
};
#include "client.inc"

std::wstring Say(const std::vector<std::string>& strings) {
    std::string packet(1, '\1');
    for (const auto& text : strings) {
        packet += text;
        packet += '\0';
    }
    // An exact heap copy, so a read past the message is an error.
    std::vector<char> bytes(packet.begin(), packet.end());
    CHudSayText owner;
    assert(owner.MsgFunc_SayText("SayText", static_cast<int>(bytes.size()), bytes.data()) == 1);
    return shown;
}

void CheckChat() {
    g_PlayerInfoList[1].name = "Alpha";
    // Stock and ReGameDLL chat, a name change and plugin text.
    assert(Say({"#Cstrike_Name_Change", "Old", "New"}).find(L"Old") != std::wstring::npos);
    assert(shown.find(L"New") != std::wstring::npos && shown.find(L'%') == std::wstring::npos);
    assert(Say({"\2%s\1 :  %s", "", "hello 100%"}) == L"\2Alpha\1 :  hello 100%");
    assert(Say({"\4[plugin]\1 done"}) == L"\4[plugin]\1 done");
    assert(Say({"%s%s%s%s", "a", "b", "c", "d"}) == L"abcd");
    assert(Say({"50%% of %s", "all"}) == L"50% of all");
    assert(Say({"%d %n %x"}) == L" d  n  x");

    // A plugin put the text of another player into the format. The localized words bring two arguments each.
    Say({"%s : #Cstrike_Name_Change #Cstrike_Name_Change #Cstrike_Name_Change", "Alpha", "b", "c", "d"});
    assert(shown.compare(0, 8, L"Alpha : ") == 0);
    Say({"%s #Cstrike_TitlesTXT_Vote #Cstrike_TitlesTXT_Votes", "Alpha"});
    std::string every = "%s";
    for (const auto& token : tokens) {
        Say({"%s " + token.first + " " + token.first + " " + token.first, "x"});
        Say({token.first + " %s%s%s%s " + token.first, "x"});
        every += token.first;
    }
    Say({every, "x"});

    char sentence[] = "%!MRAD_GO go go";
    CHudSayText().FindAudMessage(sentence, 0, 100);
    assert(playedSound == "!MRAD_GO go go");
}

#if __has_include("message_format.h")
void CheckExpander() {
    using namespace cse::messageformat;
    const char* const narrow[kMaxArguments]{"alpha", "7", "charlie", ""};
    const wchar_t* const wide[kMaxArguments]{L"alpha", L"7", L"charlie", L""};
    for (const char* title : titles) {
        char expected[1024];
        std::snprintf(expected, sizeof(expected), title, narrow[0], narrow[1], narrow[2], narrow[3]);
        assert(Expand(title, narrow, Style::Printf) == expected);
        wchar_t format[1024];
        wchar_t wideExpected[1024]{};
        vgui2::localize()->ConvertANSIToUnicode(title, format, sizeof(format));
        CseLegacySnwprintf(wideExpected, ARRAYSIZE(wideExpected), format, wide[0], wide[1], wide[2], wide[3]);
        assert(Expand<wchar_t>(format, wide, Style::Printf) == wideExpected);
    }
    for (const wchar_t* translation : translations) {
        wchar_t expected[2048];
        vgui2::localize()->ConstructString(expected, sizeof(expected), const_cast<wchar_t*>(translation), 4,
            wide[0], wide[1], wide[2], wide[3]);
        const std::wstring text = translation;
        // Percent-escapes and unnumbered arguments are not part of the localized grammar.
        if (text.find(L"%%") == std::wstring::npos && text.find(L"%s ") == std::wstring::npos) {
            assert(Expand<wchar_t>(translation, wide, Style::Localized) == expected);
        }
    }
    assert(Expand("%s%s%s%s%s%s", narrow, Style::Printf) == "alpha7charlie");
    assert(Expand("%n %d 100% %", narrow, Style::Printf) == "%n %d 100% %");
    assert(Expand("%s2 %s9 %.3s", narrow, Style::Localized) == "7 79 cha");
    assert(Expand("%.99999999999999999999s", narrow, Style::Printf) == "alpha");
}
#endif

int main() {
    CheckChat();
#if __has_include("message_format.h")
    CheckExpander();
#endif
    std::puts("PASS: chat words cannot add format arguments; bundled strings match printf.");
}

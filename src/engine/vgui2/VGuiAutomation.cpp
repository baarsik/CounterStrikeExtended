#include "VGuiAutomation.h"

#include "../cmd.h"
#include "../common.h"
#include "../conprint.h"
#include "../cvar.h"
#include "../sys.h"
#include "../vgui/IInput.h"
#include "../vgui/IInputInternal.h"
#include "../vgui/IPanel.h"
#include "../vgui/ISurface.h"
#include "../vgui/IVGui.h"
#include "../vgui/KeyValues.h"
#include "../../vgui2/controls/AutomationInfo.h"
#include "../../vgui2/controls/controls.h"
#include "vgui/KeyCode.h"
#include "vgui/MouseCode.h"

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

extern vgui2::IInputInternal* g_InputInternal;

namespace cse::vgui_automation {
namespace {

namespace automation = vgui2::automation;

// Every line the toolkit prints starts with this, so logs can be filtered for it.
constexpr char LinePrefix[] = "[vgui] ";
constexpr float RequiredDeveloperLevel = 1.0f;
// Launch parameter naming the folder of the command inbox and the results log.
constexpr char AutomationParameter[] = "-automation";
constexpr char InboxFileName[] = "commands.cfg";
constexpr char ResultsFileName[] = "results.log";
// Internal command that vgui_then queues behind its console command to learn when that command has run.
constexpr char ThenDoneCommand[] = "_vgui_then_done";
constexpr double InboxPollSeconds = 0.05;
// vgui_waitfor re-reads the panel tree this often rather than every frame.
constexpr double WaitPollSeconds = 0.1;
constexpr double DefaultWaitTimeoutSeconds = 10.0;
// Candidates listed when a selector that must name one element matches several.
constexpr int MaxReportedCandidates = 8;
// Characters of text a dump line shows; vgui_info shows the full text.
constexpr std::size_t MaxDumpTextBytes = 160;
// Cursor moves between the press and the release of a drag.
constexpr int DragMoveFrames = 8;
constexpr int MaxScrollSteps = 100;
// Probe points per axis when the centre of an element is covered by another panel.
constexpr int ProbeGridPoints = 5;
// The console command buffer holds 16 KiB, and other commands may already be waiting in it.
constexpr std::size_t MaxInboxBytes = 8 * 1024;
// The inbox is read in pieces of this size.
constexpr std::size_t InboxReadChunkBytes = 4096;
// The console copies each command into a 1024-byte line buffer and cuts longer commands short.
constexpr std::size_t MaxCommandLineBytes = 1023;
// Spaces per nesting level in dumps.
constexpr std::size_t DumpIndentSpaces = 2;
// Room for any double printed with "%gs".
constexpr std::size_t SecondsTextBytes = 32;
// Room for the six-character JSON escape of a control character and its terminator.
constexpr std::size_t EscapedCharacterBytes = 8;

constexpr std::uint32_t HighSurrogateFirst = 0xD800;
constexpr std::uint32_t HighSurrogateLast = 0xDBFF;
constexpr std::uint32_t LowSurrogateFirst = 0xDC00;
constexpr std::uint32_t LowSurrogateLast = 0xDFFF;
constexpr std::uint32_t SupplementaryPlaneBase = 0x10000;
constexpr int SurrogateShift = 10;

GameUIControl g_gameUI{};
bool g_registered = false;
std::string g_inboxPath;
std::FILE* g_results = nullptr;
double g_nextInboxPoll = 0.0;
bool g_reportedInboxWaiting = false;
// The directory passed with -automation. The inbox opens once the results log in it can be created.
std::string g_automationDirectory;
bool g_reportedResultsFailure = false;
// Tickets of vgui_then console commands that were queued and that have run.
int g_thenIssued = 0;
int g_thenCompleted = 0;

struct CursorOverride {
    bool active = false;
    int x = 0;
    int y = 0;
};
CursorOverride g_cursor;

// ---------------------------------------------------------------------------------------------------------------------
// Output

void Emit(const std::string& line) {
    Con_Printf("%s%s\n", LinePrefix, line.c_str());
    if (g_results) {
        std::fprintf(g_results, "%s%s\n", LinePrefix, line.c_str());
        std::fflush(g_results);
    }
}

void ReportFailure(const std::string& line);

// Reports a failure and skips the commands queued after it, which were written expecting it to succeed.
void Fail(const std::string& verb, const std::string& reason) {
    ReportFailure("fail " + verb + ": " + reason);
}

void AppendUtf8(std::string& out, std::uint32_t codePoint) {
    constexpr std::uint32_t OneByteLimit = 0x80;
    constexpr std::uint32_t TwoByteLimit = 0x800;
    constexpr std::uint32_t ThreeByteLimit = 0x10000;
    constexpr std::uint32_t ContinuationMask = 0x3F;
    constexpr std::uint32_t ContinuationTag = 0x80;
    constexpr std::uint32_t TwoByteTag = 0xC0;
    constexpr std::uint32_t ThreeByteTag = 0xE0;
    constexpr std::uint32_t FourByteTag = 0xF0;
    constexpr int ContinuationBits = 6;
    if (codePoint < OneByteLimit) {
        out += static_cast<char>(codePoint);
    } else if (codePoint < TwoByteLimit) {
        out += static_cast<char>(TwoByteTag | (codePoint >> ContinuationBits));
        out += static_cast<char>(ContinuationTag | (codePoint & ContinuationMask));
    } else if (codePoint < ThreeByteLimit) {
        out += static_cast<char>(ThreeByteTag | (codePoint >> (2 * ContinuationBits)));
        out += static_cast<char>(ContinuationTag | ((codePoint >> ContinuationBits) & ContinuationMask));
        out += static_cast<char>(ContinuationTag | (codePoint & ContinuationMask));
    } else {
        out += static_cast<char>(FourByteTag | (codePoint >> (3 * ContinuationBits)));
        out += static_cast<char>(ContinuationTag | ((codePoint >> (2 * ContinuationBits)) & ContinuationMask));
        out += static_cast<char>(ContinuationTag | ((codePoint >> ContinuationBits) & ContinuationMask));
        out += static_cast<char>(ContinuationTag | (codePoint & ContinuationMask));
    }
}

std::string ToUtf8(const wchar_t* text) {
    std::string out;
    if (!text) {
        return out;
    }
    for (const wchar_t* character = text; *character != L'\0'; ++character) {
        std::uint32_t codePoint = static_cast<std::uint32_t>(*character);
        const std::uint32_t next = static_cast<std::uint32_t>(character[1]);
        if (codePoint >= HighSurrogateFirst && codePoint <= HighSurrogateLast && next >= LowSurrogateFirst &&
            next <= LowSurrogateLast) {
            codePoint = SupplementaryPlaneBase + ((codePoint - HighSurrogateFirst) << SurrogateShift) +
                        (next - LowSurrogateFirst);
            ++character;
        }
        AppendUtf8(out, codePoint);
    }
    return out;
}

// Decodes UTF-8 into wide characters for typing; invalid bytes are dropped.
std::wstring FromUtf8(const std::string& text) {
    constexpr unsigned char ContinuationMask = 0xC0;
    constexpr unsigned char ContinuationTag = 0x80;
    constexpr unsigned char TwoByteMask = 0xE0;
    constexpr unsigned char TwoByteTag = 0xC0;
    constexpr unsigned char ThreeByteMask = 0xF0;
    constexpr unsigned char ThreeByteTag = 0xE0;
    constexpr unsigned char FourByteMask = 0xF8;
    constexpr unsigned char FourByteTag = 0xF0;
    constexpr unsigned char PayloadMask = 0x3F;
    constexpr int ContinuationBits = 6;
    std::wstring out;
    std::size_t index = 0;
    while (index < text.size()) {
        const unsigned char lead = static_cast<unsigned char>(text[index]);
        int length = 0;
        std::uint32_t codePoint = 0;
        if (lead < ContinuationTag) {
            length = 1;
            codePoint = lead;
        } else if ((lead & TwoByteMask) == TwoByteTag) {
            length = 2;
            codePoint = lead & static_cast<unsigned char>(~TwoByteMask);
        } else if ((lead & ThreeByteMask) == ThreeByteTag) {
            length = 3;
            codePoint = lead & static_cast<unsigned char>(~ThreeByteMask);
        } else if ((lead & FourByteMask) == FourByteTag) {
            length = 4;
            codePoint = lead & static_cast<unsigned char>(~FourByteMask);
        } else {
            ++index;
            continue;
        }
        if (index + static_cast<std::size_t>(length) > text.size()) {
            break;
        }
        bool valid = true;
        for (int offset = 1; offset < length; ++offset) {
            const unsigned char byte = static_cast<unsigned char>(text[index + offset]);
            if ((byte & ContinuationMask) != ContinuationTag) {
                valid = false;
                break;
            }
            codePoint = (codePoint << ContinuationBits) | (byte & PayloadMask);
        }
        index += valid ? static_cast<std::size_t>(length) : 1;
        if (!valid) {
            continue;
        }
        if (sizeof(wchar_t) == 2 && codePoint >= SupplementaryPlaneBase) {
            const std::uint32_t offset = codePoint - SupplementaryPlaneBase;
            out += static_cast<wchar_t>(HighSurrogateFirst + (offset >> SurrogateShift));
            out += static_cast<wchar_t>(LowSurrogateFirst + (offset & ((1u << SurrogateShift) - 1)));
        } else {
            out += static_cast<wchar_t>(codePoint);
        }
    }
    return out;
}

// Quotes text the way JSON does, so a line stays one line and can be parsed back.
std::string Quote(const std::string& text, std::size_t maxBytes = std::string::npos) {
    constexpr unsigned char FirstPrintable = 0x20;
    std::string out = "\"";
    std::size_t length = text.size();
    bool truncated = false;
    if (length > maxBytes) {
        length = maxBytes;
        // Do not cut a UTF-8 sequence in half.
        constexpr unsigned char ContinuationMask = 0xC0;
        constexpr unsigned char ContinuationTag = 0x80;
        while (length > 0 && (static_cast<unsigned char>(text[length]) & ContinuationMask) == ContinuationTag) {
            --length;
        }
        truncated = true;
    }
    for (std::size_t index = 0; index < length; ++index) {
        const char character = text[index];
        switch (character) {
        case '"':
            out += "\\\"";
            break;
        case '\\':
            out += "\\\\";
            break;
        case '\n':
            out += "\\n";
            break;
        case '\r':
            out += "\\r";
            break;
        case '\t':
            out += "\\t";
            break;
        default:
            if (static_cast<unsigned char>(character) < FirstPrintable) {
                char escaped[EscapedCharacterBytes];
                std::snprintf(escaped, sizeof(escaped), "\\u%04x", static_cast<unsigned>(character));
                out += escaped;
            } else {
                out += character;
            }
            break;
        }
    }
    if (truncated) {
        out += "...";
    }
    out += "\"";
    return out;
}

// ASCII-only character tests. The C library's versions follow the process locale, which can treat UTF-8 bytes such as
// 0xA0 as spaces or letters.
bool IsAsciiSpace(char character) {
    return character == ' ' || character == '\t' || character == '\n' || character == '\r' || character == '\v' ||
           character == '\f';
}

bool IsAsciiLower(char character) {
    return character >= 'a' && character <= 'z';
}

char AsciiLower(char character) {
    return character >= 'A' && character <= 'Z' ? static_cast<char>(character - 'A' + 'a') : character;
}

std::string Lower(std::string text) {
    for (char& character : text) {
        character = AsciiLower(character);
    }
    return text;
}

std::string Trim(const std::string& text) {
    std::size_t first = 0;
    std::size_t last = text.size();
    while (first < last && IsAsciiSpace(text[first])) {
        ++first;
    }
    while (last > first && IsAsciiSpace(text[last - 1])) {
        --last;
    }
    return text.substr(first, last - first);
}

// Lower case for the scripts the game's translations use: Latin, Greek and Cyrillic. Other characters stay as they
// are. The C library cannot do this, because its wide-character case mapping depends on the process locale.
wchar_t FoldCase(wchar_t character) {
    const std::uint32_t code = static_cast<std::uint32_t>(character);
    // Upper-case letters whose lower-case forms sit at a fixed distance.
    struct OffsetRange {
        std::uint32_t first;
        std::uint32_t last;
        std::uint32_t offset;
    };
    static constexpr OffsetRange offsetRanges[] = {
        {0x0041, 0x005A, 0x20}, // Basic Latin A-Z
        {0x00C0, 0x00D6, 0x20}, // Latin-1 letters before the multiplication sign
        {0x00D8, 0x00DE, 0x20}, // Latin-1 letters after it
        {0x0388, 0x038A, 0x25}, // Greek accented Epsilon, Eta, Iota
        {0x038E, 0x038F, 0x3F}, // Greek accented Upsilon, Omega
        {0x0391, 0x03A1, 0x20}, // Greek Alpha to Rho
        {0x03A3, 0x03AB, 0x20}, // Greek Sigma to Upsilon with dialytika
        {0x0400, 0x040F, 0x50}, // Cyrillic extensions such as Ukrainian and Serbian letters
        {0x0410, 0x042F, 0x20}, // Cyrillic basic alphabet
    };
    // Blocks that alternate upper- and lower-case letters, starting with an upper-case one.
    struct PairRange {
        std::uint32_t first;
        std::uint32_t last;
    };
    static constexpr PairRange pairRanges[] = {
        {0x0100, 0x012F}, {0x0132, 0x0137}, {0x0139, 0x0148}, {0x014A, 0x0177}, {0x0179, 0x017E}, // Latin Extended-A
        {0x0460, 0x0481}, {0x048A, 0x04BF},                                                         // Cyrillic
    };
    // Letters whose lower-case forms sit outside their block.
    struct Single {
        std::uint32_t upper;
        std::uint32_t lower;
    };
    static constexpr Single singles[] = {
        {0x0130, 0x0069}, // Latin capital I with dot above
        {0x0178, 0x00FF}, // Latin capital Y with diaeresis
        {0x0386, 0x03AC}, // Greek accented Alpha
        {0x038C, 0x03CC}, // Greek accented Omicron
    };
    for (const OffsetRange& range : offsetRanges) {
        if (code >= range.first && code <= range.last) {
            return static_cast<wchar_t>(code + range.offset);
        }
    }
    for (const PairRange& range : pairRanges) {
        if (code >= range.first && code <= range.last && (code - range.first) % 2 == 0) {
            return static_cast<wchar_t>(code + 1);
        }
    }
    for (const Single& single : singles) {
        if (code == single.upper) {
            return static_cast<wchar_t>(single.lower);
        }
    }
    return character;
}

// Text as a person reads it: case, surrounding space and hotkey ampersands do not matter.
std::string NormalizeText(const std::string& text) {
    std::string out;
    for (char character : text) {
        if (character != '&') {
            out += character;
        }
    }
    std::wstring folded = FromUtf8(Trim(out));
    for (wchar_t& character : folded) {
        character = FoldCase(character);
    }
    return ToUtf8(folded.c_str());
}

// Label text as drawn: a single '&' marks the next character as the hotkey and is hidden, "&&" draws one '&'.
std::string DrawnLabelText(const std::string& text) {
    std::string out;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == '&' && index + 1 < text.size()) {
            ++index;
        }
        out += text[index];
    }
    return out;
}

// "0.5s" rather than "0.500000s".
std::string SecondsText(double seconds) {
    char text[SecondsTextBytes];
    std::snprintf(text, sizeof(text), "%gs", seconds);
    return text;
}

bool ParseInt(const std::string& text, int& value) {
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    const long parsed = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0') {
        return false;
    }
    value = static_cast<int>(parsed);
    return true;
}

bool ParseDouble(const std::string& text, double& value) {
    if (text.empty()) {
        return false;
    }
    char* end = nullptr;
    value = std::strtod(text.c_str(), &end);
    return end != text.c_str() && *end == '\0';
}

bool ParsePoint(const std::string& text, int& x, int& y) {
    const std::size_t comma = text.find(',');
    return comma != std::string::npos && ParseInt(Trim(text.substr(0, comma)), x) &&
           ParseInt(Trim(text.substr(comma + 1)), y);
}

// Case-insensitive glob with '*' and '?'.
bool GlobMatch(const char* pattern, const char* text) {
    while (*pattern != '\0') {
        if (*pattern == '*') {
            while (*pattern == '*') {
                ++pattern;
            }
            if (*pattern == '\0') {
                return true;
            }
            for (const char* rest = text; *rest != '\0'; ++rest) {
                if (GlobMatch(pattern, rest)) {
                    return true;
                }
            }
            return false;
        }
        if (*text == '\0') {
            return false;
        }
        if (*pattern != '?' && AsciiLower(*pattern) != AsciiLower(*text)) {
            return false;
        }
        ++pattern;
        ++text;
    }
    return *text == '\0';
}

std::vector<std::string> Split(const std::string& text, const std::string& separator) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (true) {
        const std::size_t found = text.find(separator, start);
        if (found == std::string::npos) {
            parts.push_back(text.substr(start));
            break;
        }
        parts.push_back(text.substr(start, found - start));
        start = found + separator.size();
    }
    return parts;
}

// Appends text to the console command buffer. The engine drops text that does not fit, without telling the caller,
// so this checks first and reports whether the text was added.
bool AddConsoleText(const std::string& text) {
    if (static_cast<std::size_t>(cmd_text.cursize) + text.size() >= static_cast<std::size_t>(cmd_text.maxsize)) {
        return false;
    }
    Cbuf_AddText(text.c_str());
    return true;
}

// The longest command in console text, split the way the console splits it: at line ends and at semicolons
// outside double quotes.
std::size_t LongestCommandBytes(const std::string& text) {
    std::size_t longest = 0;
    std::size_t length = 0;
    bool quoted = false;
    for (char character : text) {
        if (character == '"') {
            quoted = !quoted;
        }
        if (character == '\n' || (character == ';' && !quoted)) {
            longest = std::max(longest, length);
            length = 0;
            // The console counts quotes from the start of each command.
            quoted = false;
            continue;
        }
        ++length;
    }
    return std::max(longest, length);
}

bool DeveloperEnabled() {
    return developer.value >= RequiredDeveloperLevel;
}

bool VguiReady() {
    return g_InputInternal && vgui2::surface() && vgui2::surface()->GetEmbeddedPanel();
}

// ---------------------------------------------------------------------------------------------------------------------
// Panel tree snapshot

struct Item {
    int row = 0;
    std::string text;
    bool selected = false;
    bool hasRect = false;
    int x = 0;
    int y = 0;
    int wide = 0;
    int tall = 0;
};

// A control-specific value such as checked or command, as the control reported it.
struct Field {
    std::string name;
    std::string value;
    // Strings print quoted so spaces stay readable; numbers print as they are.
    bool quoted = false;
};

struct Element {
    vgui2::VPANEL panel = 0;
    vgui2::HPanel handle = 0;
    int parent = -1;
    int depth = 0;
    std::string name;
    std::string className;
    std::string path;
    std::vector<std::string> pathSegments;
    std::string role;
    std::string text;
    std::vector<Field> fields;
    std::vector<Item> items;
    bool described = false;
    int x = 0;
    int y = 0;
    int wide = 0;
    int tall = 0;
    // Part of the element that is drawn, after clipping by its parents.
    int clipX0 = 0;
    int clipY0 = 0;
    int clipX1 = 0;
    int clipY1 = 0;
    bool shown = false;
    bool visible = false;
    bool enabled = false;
    bool popup = false;
    bool mouseInput = false;
    bool keyboardInput = false;
};

struct Snapshot {
    std::vector<Element> elements;

    int IndexOf(vgui2::VPANEL panel) const {
        for (std::size_t index = 0; index < elements.size(); ++index) {
            if (elements[index].panel == panel) {
                return static_cast<int>(index);
            }
        }
        return -1;
    }
};

void ReadInfo(Element& element) {
    KeyValues* info = new KeyValues(automation::RequestName);
    const bool answered = vgui2::ipanel()->RequestInfo(element.panel, info) &&
                          info->GetPtr(automation::PanelField, nullptr) == reinterpret_cast<void*>(element.panel);
    element.described = answered;
    element.role = "panel";
    if (!answered) {
        info->deleteThis();
        return;
    }
    element.role = info->GetString(automation::RoleField, "panel");
    element.text = ToUtf8(info->GetWString(automation::TextField, L""));
    // Roles whose text comes from a Label, which hides hotkey markers when it draws.
    static const char* const labelRoles[] = {"label", "button", "toggle", "checkbox", "radio", "menuitem", "tab"};
    for (const char* role : labelRoles) {
        if (element.role == role) {
            element.text = DrawnLabelText(element.text);
            break;
        }
    }
    for (KeyValues* key = info->GetFirstSubKey(); key; key = key->GetNextKey()) {
        // KeyValues keeps the casing it first saw for a name, which may come from another module.
        const std::string keyName = Lower(key->GetName());
        if (keyName == automation::PanelField || keyName == automation::RoleField ||
            keyName == automation::TextField || keyName == automation::ItemsField) {
            continue;
        }
        switch (key->GetDataType(nullptr)) {
        case KeyValues::TYPE_WSTRING:
            element.fields.push_back(Field{keyName, ToUtf8(key->GetWString(nullptr, L"")), true});
            break;
        case KeyValues::TYPE_STRING:
            element.fields.push_back(Field{keyName, key->GetString(nullptr, ""), true});
            break;
        case KeyValues::TYPE_INT:
        case KeyValues::TYPE_FLOAT:
            element.fields.push_back(Field{keyName, key->GetString(nullptr, ""), false});
            break;
        default:
            break;
        }
    }
    if (KeyValues* items = info->FindKey(automation::ItemsField, false)) {
        int index = 0;
        for (KeyValues* entry = items->GetFirstSubKey(); entry; entry = entry->GetNextKey()) {
            Item item;
            item.row = entry->GetInt(automation::ItemRowField, index);
            item.text = ToUtf8(entry->GetWString(automation::TextField, L""));
            item.selected = entry->GetInt(automation::SelectedField, 0) != 0;
            item.hasRect = entry->FindKey(automation::ItemXField, false) != nullptr;
            if (item.hasRect) {
                item.x = element.x + entry->GetInt(automation::ItemXField, 0);
                item.y = element.y + entry->GetInt(automation::ItemYField, 0);
                item.wide = entry->GetInt(automation::ItemWideField, 0);
                item.tall = entry->GetInt(automation::ItemTallField, 0);
            }
            element.items.push_back(std::move(item));
            ++index;
        }
    }
    info->deleteThis();
}

std::string BaseSegment(vgui2::VPANEL panel) {
    const char* name = vgui2::ipanel()->GetName(panel);
    std::string segment = name && name[0] ? name : vgui2::ipanel()->GetClassName(panel);
    if (segment.empty()) {
        segment = "?";
    }
    for (char& character : segment) {
        if (character == '/') {
            character = '_';
        }
    }
    return segment;
}

void Collect(Snapshot& snapshot, std::unordered_set<vgui2::VPANEL>& seen, vgui2::VPANEL panel, int parent,
             const std::string& segment, bool ancestorsShown) {
    if (!panel || !seen.insert(panel).second) {
        return;
    }
    vgui2::IPanel* panels = vgui2::ipanel();
    Element element;
    element.panel = panel;
    element.handle = vgui2::ivgui()->PanelToHandle(panel);
    element.parent = parent;
    element.depth = parent >= 0 ? snapshot.elements[parent].depth + 1 : 0;
    const char* name = panels->GetName(panel);
    const char* className = panels->GetClassName(panel);
    element.name = name ? name : "";
    element.className = className ? className : "";
    if (parent >= 0) {
        element.pathSegments = snapshot.elements[parent].pathSegments;
        element.path = snapshot.elements[parent].path + "/";
    }
    element.pathSegments.push_back(segment);
    element.path += segment;
    panels->GetAbsPos(panel, element.x, element.y);
    panels->GetSize(panel, element.wide, element.tall);
    panels->GetClipRect(panel, element.clipX0, element.clipY0, element.clipX1, element.clipY1);
    element.popup = panels->IsPopup(panel);
    bool shown = panels->IsVisible(panel);
    if (element.popup && vgui2::surface()->IsMinimized(panel)) {
        shown = false;
    }
    element.shown = ancestorsShown && shown;
    element.visible = element.shown && element.clipX1 > element.clipX0 && element.clipY1 > element.clipY0;
    element.enabled = panels->IsEnabled(panel);
    element.mouseInput = panels->IsMouseInputEnabled(panel);
    element.keyboardInput = panels->IsKeyBoardInputEnabled(panel);
    ReadInfo(element);

    const int index = static_cast<int>(snapshot.elements.size());
    const bool childrenShown = element.shown;
    snapshot.elements.push_back(std::move(element));

    const int childCount = panels->GetChildCount(panel);
    std::vector<vgui2::VPANEL> children;
    std::vector<std::string> segments;
    for (int child = 0; child < childCount; ++child) {
        children.push_back(panels->GetChild(panel, child));
        segments.push_back(BaseSegment(children.back()));
    }
    // Siblings that share a name get their ordinal among those siblings in tree order, so every path is unique
    // and stays the same while panels move. The visit order is screen order, top to bottom and left to right.
    std::vector<std::size_t> order;
    std::vector<std::pair<int, int>> positions;
    for (std::size_t child = 0; child < children.size(); ++child) {
        int x = 0;
        int y = 0;
        panels->GetAbsPos(children[child], x, y);
        positions.emplace_back(y, x);
        order.push_back(child);
    }
    std::stable_sort(order.begin(), order.end(),
                     [&positions](std::size_t left, std::size_t right) { return positions[left] < positions[right]; });
    for (std::size_t child : order) {
        int ordinal = 0;
        int duplicates = 0;
        for (std::size_t other = 0; other < segments.size(); ++other) {
            if (segments[other] == segments[child]) {
                if (other < child) {
                    ++ordinal;
                }
                ++duplicates;
            }
        }
        std::string childSegment = segments[child];
        if (duplicates > 1) {
            childSegment += "[" + std::to_string(ordinal) + "]";
        }
        Collect(snapshot, seen, children[child], index, childSegment, childrenShown);
    }
}

Snapshot TakeSnapshot() {
    Snapshot snapshot;
    std::unordered_set<vgui2::VPANEL> seen;
    vgui2::ISurface* surface = vgui2::surface();
    const vgui2::VPANEL root = surface->GetEmbeddedPanel();
    Collect(snapshot, seen, root, -1, BaseSegment(root), true);
    // Popups whose parent chain does not reach the root are listed as roots of their own.
    for (int index = 0; index < surface->GetPopupCount(); ++index) {
        const vgui2::VPANEL popup = surface->GetPopup(index);
        if (popup && !seen.count(popup) && !vgui2::ipanel()->HasParent(popup, root)) {
            Collect(snapshot, seen, popup, -1, BaseSegment(popup), true);
        }
    }
    return snapshot;
}

// ---------------------------------------------------------------------------------------------------------------------
// Hit testing, mirroring how VGUI picks the panel under the cursor

struct Hit {
    vgui2::VPANEL panel = 0;
    std::string blocked;
};

Hit HitTest(int x, int y) {
    Hit hit;
    vgui2::ISurface* surface = vgui2::surface();
    vgui2::IPanel* panels = vgui2::ipanel();
    if (!surface->IsCursorVisible()) {
        hit.blocked = "the VGUI cursor is hidden, so VGUI ignores the mouse (no menu is open)";
        return hit;
    }
    if (!surface->IsWithin(x, y)) {
        hit.blocked = "the point is outside the game window";
        return hit;
    }
    for (int index = surface->GetPopupCount() - 1; index >= 0 && !hit.panel; --index) {
        const vgui2::VPANEL popup = surface->GetPopup(index);
        bool visible = !surface->IsMinimized(popup);
        for (vgui2::VPANEL panel = popup; visible && panel && panels->GetParent(panel);
             panel = panels->GetParent(panel)) {
            visible = panels->IsVisible(panel);
        }
        if (visible && panels->IsMouseInputEnabled(popup)) {
            hit.panel = panels->IsWithinTraverse(popup, x, y, false);
        }
    }
    if (!hit.panel) {
        if (const vgui2::VPANEL root = surface->GetEmbeddedPanel()) {
            hit.panel = panels->IsWithinTraverse(root, x, y, false);
        }
    }
    const vgui2::VPANEL modal = vgui2::input()->GetAppModalSurface();
    if (hit.panel && modal && !panels->HasParent(hit.panel, modal)) {
        hit.blocked = "a modal dialog (" + BaseSegment(modal) + ") takes all input";
        hit.panel = 0;
    }
    if (!hit.panel && hit.blocked.empty()) {
        hit.blocked = "no panel takes the mouse at this point";
    }
    return hit;
}

bool Receives(vgui2::VPANEL hit, vgui2::VPANEL target) {
    return hit && (hit == target || vgui2::ipanel()->HasParent(hit, target));
}

// ---------------------------------------------------------------------------------------------------------------------
// Element description

std::string HandleText(vgui2::VPANEL panel) {
    return panel ? "#" + std::to_string(vgui2::ivgui()->PanelToHandle(panel)) : std::string("none");
}

std::string RectText(int x, int y, int wide, int tall) {
    return std::to_string(x) + "," + std::to_string(y) + "," + std::to_string(wide) + "," + std::to_string(tall);
}

std::string ElementLine(const Element& element, std::size_t maxTextBytes) {
    std::string line = "#" + std::to_string(element.handle) + " " + element.role;
    if (!element.text.empty()) {
        line += " " + Quote(element.text, maxTextBytes);
    }
    line += " path=" + Quote(element.path);
    line += " class=" + element.className;
    line += " rect=" + RectText(element.x, element.y, element.wide, element.tall);
    if (!element.shown) {
        line += " hidden";
    } else if (!element.visible) {
        line += " clipped";
    }
    if (!element.enabled) {
        line += " disabled";
    }
    if (element.popup) {
        line += " popup";
    }
    if (!element.mouseInput) {
        line += " nomouse";
    }
    if (!element.described) {
        line += " undescribed";
    }
    if (element.panel == vgui2::input()->GetFocus()) {
        line += " focus";
    }
    if (element.panel == vgui2::input()->GetAppModalSurface()) {
        line += " modal";
    }
    for (const Field& field : element.fields) {
        line += " " + field.name + "=" + (field.quoted ? Quote(field.value) : field.value);
    }
    return line;
}

std::string ItemLine(const Item& item) {
    std::string line = "item row=" + std::to_string(item.row) + " " + Quote(item.text, MaxDumpTextBytes);
    if (item.hasRect) {
        line += " rect=" + RectText(item.x, item.y, item.wide, item.tall);
    }
    if (item.selected) {
        line += " selected";
    }
    return line;
}

// Elements a dump lists unless asked for everything: what a person could read or operate.
bool IsInteresting(const Element& element) {
    if (element.role == "panel") {
        return false;
    }
    if (element.role == "label") {
        return !element.text.empty();
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Selectors

struct Condition {
    enum class Kind { Handle, Name, Path, TextEquals, TextContains, Role, Class, Field };
    Kind kind = Kind::Name;
    // The field a Field condition tests, such as "checked" or "command".
    std::string field;
    std::string value;
    vgui2::HPanel handle = 0;
    bool anchored = false;
    std::vector<std::string> segments;
};

struct Selector {
    bool isPoint = false;
    int x = 0;
    int y = 0;
    bool byHandle = false;
    // Scopes separated by ">>": each later scope must be inside an element that matches the one before.
    std::vector<std::vector<Condition>> chain;
    std::string source;
};

// In selectors a backslash makes the next character literal, so values can hold the separators "&", ">>" and "/".
constexpr char SelectorEscape = '\\';

// Splits at separators that are not escaped, keeping the escapes for the parts to read.
std::vector<std::string> SplitUnescaped(const std::string& text, const std::string& separator) {
    std::vector<std::string> parts;
    std::string part;
    for (std::size_t index = 0; index < text.size();) {
        if (text[index] == SelectorEscape && index + 1 < text.size()) {
            part += text.substr(index, 2);
            index += 2;
        } else if (text.compare(index, separator.size(), separator) == 0) {
            parts.push_back(std::move(part));
            part.clear();
            index += separator.size();
        } else {
            part += text[index++];
        }
    }
    parts.push_back(std::move(part));
    return parts;
}

bool HasUnescaped(const std::string& text, char character) {
    return SplitUnescaped(text, std::string(1, character)).size() > 1;
}

std::string Unescape(const std::string& text) {
    std::string out;
    for (std::size_t index = 0; index < text.size(); ++index) {
        if (text[index] == SelectorEscape && index + 1 < text.size()) {
            ++index;
        }
        out += text[index];
    }
    return out;
}

// Field names as controls report them: a lower-case letter, then lower-case letters, digits or underscores.
bool IsFieldName(const std::string& text) {
    if (text.empty() || !IsAsciiLower(text[0])) {
        return false;
    }
    return std::all_of(text.begin(), text.end(), [](char character) {
        return IsAsciiLower(character) || (character >= '0' && character <= '9') || character == '_';
    });
}

bool ParseCondition(const std::string& text, Condition& condition, std::string& error) {
    struct Prefix {
        const char* text;
        Condition::Kind kind;
    };
    static const Prefix prefixes[] = {
        {"name=", Condition::Kind::Name},           {"path=", Condition::Kind::Path},
        {"text=", Condition::Kind::TextEquals},     {"text~", Condition::Kind::TextContains},
        {"role=", Condition::Kind::Role},           {"class=", Condition::Kind::Class},
    };
    if (text.empty()) {
        error = "empty condition";
        return false;
    }
    // "#123" is an element id. Other names that start with '#' are localization tokens, which VGUI often uses as
    // panel names, so they are names.
    int handle = 0;
    if (text[0] == '#' && ParseInt(text.substr(1), handle)) {
        if (handle <= 0) {
            error = "bad element id " + Quote(text);
            return false;
        }
        condition.kind = Condition::Kind::Handle;
        condition.handle = static_cast<vgui2::HPanel>(handle);
        return true;
    }
    const std::string lower = Lower(text);
    bool prefixed = false;
    for (const Prefix& prefix : prefixes) {
        const std::size_t length = std::strlen(prefix.text);
        if (lower.compare(0, length, prefix.text) == 0) {
            condition.kind = prefix.kind;
            condition.value = text.substr(length);
            prefixed = true;
            break;
        }
    }
    // Any other "<field>=<value>" tests a field the control reports, such as checked=1 or command=OK. The value may
    // hold any character, '/' included.
    const std::size_t equals = text.find('=');
    if (!prefixed && equals != std::string::npos && IsFieldName(lower.substr(0, equals))) {
        condition.kind = Condition::Kind::Field;
        condition.field = lower.substr(0, equals);
        condition.value = Unescape(text.substr(equals + 1));
        return true;
    }
    const bool path = prefixed ? condition.kind == Condition::Kind::Path : HasUnescaped(text, '/');
    if (!prefixed && !path && equals != std::string::npos) {
        error = "bad condition " + Quote(text) + ", see vgui_help for the selector syntax";
        return false;
    }
    if (!prefixed) {
        condition.kind = path ? Condition::Kind::Path : Condition::Kind::Name;
        condition.value = text;
    }
    if (condition.kind == Condition::Kind::Path) {
        std::string pattern = condition.value;
        condition.anchored = !pattern.empty() && pattern[0] == '/';
        if (condition.anchored) {
            pattern.erase(0, 1);
        }
        for (const std::string& segment : SplitUnescaped(pattern, "/")) {
            condition.segments.push_back(Unescape(segment));
        }
        return true;
    }
    condition.value = Unescape(condition.value);
    if (condition.kind == Condition::Kind::TextEquals || condition.kind == Condition::Kind::TextContains) {
        condition.value = NormalizeText(condition.value);
    }
    return true;
}

bool ParseSelector(const std::string& raw, Selector& selector, std::string& error) {
    selector.source = Trim(raw);
    if (selector.source.empty()) {
        error = "missing selector";
        return false;
    }
    if (selector.source[0] == '@') {
        selector.isPoint = true;
        if (!ParsePoint(selector.source.substr(1), selector.x, selector.y)) {
            error = "bad point " + Quote(selector.source) + ", expected @x,y";
            return false;
        }
        return true;
    }
    for (const std::string& scopeText : SplitUnescaped(selector.source, ">>")) {
        std::vector<Condition> scope;
        for (const std::string& conditionText : SplitUnescaped(scopeText, "&")) {
            Condition condition;
            if (!ParseCondition(Trim(conditionText), condition, error)) {
                return false;
            }
            selector.byHandle = selector.byHandle || condition.kind == Condition::Kind::Handle;
            scope.push_back(std::move(condition));
        }
        selector.chain.push_back(std::move(scope));
    }
    return true;
}

bool MatchSegments(const std::vector<std::string>& pattern, std::size_t patternIndex,
                   const std::vector<std::string>& path, std::size_t pathIndex) {
    if (patternIndex == pattern.size()) {
        return pathIndex == path.size();
    }
    if (pattern[patternIndex] == "**") {
        for (std::size_t next = pathIndex; next <= path.size(); ++next) {
            if (MatchSegments(pattern, patternIndex + 1, path, next)) {
                return true;
            }
        }
        return false;
    }
    return pathIndex < path.size() && GlobMatch(pattern[patternIndex].c_str(), path[pathIndex].c_str()) &&
           MatchSegments(pattern, patternIndex + 1, path, pathIndex + 1);
}

bool MatchCondition(const Element& element, const Condition& condition) {
    switch (condition.kind) {
    case Condition::Kind::Handle:
        return element.handle == condition.handle;
    case Condition::Kind::Name:
        // An unnamed panel goes by its class name, as in its path.
        return GlobMatch(condition.value.c_str(), (element.name.empty() ? element.className : element.name).c_str());
    case Condition::Kind::Path:
        if (condition.anchored) {
            return MatchSegments(condition.segments, 0, element.pathSegments, 0);
        }
        for (std::size_t start = 0; start < element.pathSegments.size(); ++start) {
            if (MatchSegments(condition.segments, 0, element.pathSegments, start)) {
                return true;
            }
        }
        return false;
    case Condition::Kind::TextEquals:
        return NormalizeText(element.text) == condition.value;
    case Condition::Kind::TextContains:
        return NormalizeText(element.text).find(condition.value) != std::string::npos;
    case Condition::Kind::Role:
        return GlobMatch(condition.value.c_str(), element.role.c_str());
    case Condition::Kind::Class:
        return GlobMatch(condition.value.c_str(), element.className.c_str());
    case Condition::Kind::Field:
        for (const Field& field : element.fields) {
            if (field.name == condition.field) {
                return GlobMatch(condition.value.c_str(), field.value.c_str());
            }
        }
        return false;
    }
    return false;
}

bool MatchScope(const Element& element, const std::vector<Condition>& scope) {
    for (const Condition& condition : scope) {
        if (!MatchCondition(element, condition)) {
            return false;
        }
    }
    return true;
}

bool MatchChain(const Snapshot& snapshot, int index, const Selector& selector, std::size_t scopeIndex) {
    if (!MatchScope(snapshot.elements[index], selector.chain[scopeIndex])) {
        return false;
    }
    if (scopeIndex == 0) {
        return true;
    }
    for (int ancestor = snapshot.elements[index].parent; ancestor >= 0;
         ancestor = snapshot.elements[ancestor].parent) {
        if (MatchChain(snapshot, ancestor, selector, scopeIndex - 1)) {
            return true;
        }
    }
    return false;
}

// Visible matches, or every match when the selector names an element by id.
std::vector<int> Resolve(const Snapshot& snapshot, const Selector& selector) {
    std::vector<int> matches;
    for (std::size_t index = 0; index < snapshot.elements.size(); ++index) {
        const Element& element = snapshot.elements[index];
        if (!selector.byHandle && !element.visible) {
            continue;
        }
        if (MatchChain(snapshot, static_cast<int>(index), selector, selector.chain.size() - 1)) {
            matches.push_back(static_cast<int>(index));
        }
    }
    return matches;
}

Selector HandleSelector(vgui2::HPanel handle) {
    Selector selector;
    std::string error;
    ParseSelector("#" + std::to_string(handle), selector, error);
    return selector;
}

bool ResolveOne(const Snapshot& snapshot, const Selector& selector, int& index, std::string& error) {
    const std::vector<int> matches = Resolve(snapshot, selector);
    if (matches.empty()) {
        error = "no visible element matches " + Quote(selector.source);
        return false;
    }
    if (matches.size() > 1) {
        error = std::to_string(matches.size()) + " elements match " + Quote(selector.source) +
                "; narrow it with >> or use a path or #id:";
        for (std::size_t candidate = 0; candidate < matches.size() && candidate < MaxReportedCandidates;
             ++candidate) {
            const Element& element = snapshot.elements[matches[candidate]];
            error += " #" + std::to_string(element.handle) + " " + Quote(element.path);
        }
        return false;
    }
    index = matches.front();
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Targets: where on screen an action happens

struct TargetOptions {
    bool hasItem = false;
    int itemRow = 0;
    bool hasOffset = false;
    int offsetX = 0;
    int offsetY = 0;
};

struct Target {
    int x = 0;
    int y = 0;
    vgui2::VPANEL panel = 0;
    std::string description;
};

bool PointHits(int x, int y, vgui2::VPANEL panel) {
    return Receives(HitTest(x, y).panel, panel);
}

// "#<id> <role> <text>", how result lines name the element a command acted on.
std::string TargetDescription(const Element& element) {
    std::string description = "#" + std::to_string(element.handle) + " " + element.role;
    if (!element.text.empty()) {
        description += " " + Quote(element.text, MaxDumpTextBytes);
    }
    return description;
}

bool ResolveTarget(const Selector& selector, const TargetOptions& options, Target& target, std::string& error) {
    const Snapshot snapshot = TakeSnapshot();
    if (selector.isPoint) {
        target.x = selector.x;
        target.y = selector.y;
        const Hit hit = HitTest(target.x, target.y);
        if (!hit.panel) {
            error = hit.blocked;
            return false;
        }
        target.panel = hit.panel;
        const int hitIndex = snapshot.IndexOf(hit.panel);
        target.description = hitIndex >= 0 ? TargetDescription(snapshot.elements[hitIndex])
                                           : HandleText(hit.panel) + " " + Quote(BaseSegment(hit.panel));
        return true;
    }
    int index = -1;
    if (!ResolveOne(snapshot, selector, index, error)) {
        return false;
    }
    const Element& element = snapshot.elements[index];
    target.panel = element.panel;
    target.description = TargetDescription(element);
    if (!element.visible) {
        error = "#" + std::to_string(element.handle) + " is not visible";
        return false;
    }
    if (!element.enabled) {
        error = target.description + " is disabled";
        return false;
    }
    if (options.hasItem) {
        for (const Item& item : element.items) {
            if (item.row != options.itemRow) {
                continue;
            }
            if (!item.hasRect) {
                error = "item row " + std::to_string(options.itemRow) +
                        " has no position; open the control and click the item's own panel";
                return false;
            }
            // A row can be wider than its list, whose columns may run past the right edge, so aim at the middle of
            // the part of the row that the list shows.
            const int rowX0 = std::max(item.x, element.clipX0);
            const int rowY0 = std::max(item.y, element.clipY0);
            const int rowX1 = std::min(item.x + item.wide, element.clipX1);
            const int rowY1 = std::min(item.y + item.tall, element.clipY1);
            if (rowX1 <= rowX0 || rowY1 <= rowY0) {
                error = "item row " + std::to_string(options.itemRow) + " is outside the visible part of " +
                        target.description + "; scroll the list first";
                return false;
            }
            target.x = rowX0 + (rowX1 - rowX0) / 2;
            target.y = rowY0 + (rowY1 - rowY0) / 2;
            target.description += " item row=" + std::to_string(item.row) + " " + Quote(item.text, MaxDumpTextBytes);
            const Hit hit = HitTest(target.x, target.y);
            if (!Receives(hit.panel, element.panel)) {
                error = "item row " + std::to_string(options.itemRow) + " is covered: " +
                        (hit.panel ? "by " + HandleText(hit.panel) : hit.blocked);
                return false;
            }
            return true;
        }
        error = "item row " + std::to_string(options.itemRow) + " is not on screen; scroll the list first";
        return false;
    }
    if (options.hasOffset) {
        target.x = element.x + options.offsetX;
        target.y = element.y + options.offsetY;
        const Hit hit = HitTest(target.x, target.y);
        if (!Receives(hit.panel, element.panel)) {
            error = "the point is not on the element: " +
                    (hit.panel ? "it hits " + HandleText(hit.panel) : hit.blocked);
            return false;
        }
        return true;
    }
    // Prefer the centre of the visible part; fall back to a grid when another panel covers it.
    const int visibleX0 = element.clipX0;
    const int visibleY0 = element.clipY0;
    const int visibleWide = element.clipX1 - element.clipX0;
    const int visibleTall = element.clipY1 - element.clipY0;
    target.x = visibleX0 + visibleWide / 2;
    target.y = visibleY0 + visibleTall / 2;
    const Hit centre = HitTest(target.x, target.y);
    if (Receives(centre.panel, element.panel)) {
        return true;
    }
    for (int row = 0; row < ProbeGridPoints; ++row) {
        for (int column = 0; column < ProbeGridPoints; ++column) {
            const int x = visibleX0 + (2 * column + 1) * visibleWide / (2 * ProbeGridPoints);
            const int y = visibleY0 + (2 * row + 1) * visibleTall / (2 * ProbeGridPoints);
            if (PointHits(x, y, element.panel)) {
                target.x = x;
                target.y = y;
                return true;
            }
        }
    }
    error = target.description + " cannot be reached with the mouse: " +
            (centre.panel ? "it is covered by " + HandleText(centre.panel) + " " + Quote(BaseSegment(centre.panel))
                          : centre.blocked);
    return false;
}

void MoveCursor(int x, int y) {
    g_cursor.active = true;
    g_cursor.x = x;
    g_cursor.y = y;
    g_InputInternal->InternalCursorMoved(x, y);
    // A panel can appear under a cursor that has not moved, so refresh what the cursor is over.
    g_InputInternal->UpdateMouseFocus(x, y);
}

// ---------------------------------------------------------------------------------------------------------------------
// Keys

struct KeyName {
    const char* name;
    vgui2::KeyCode code;
};

const KeyName KeyNames[] = {
    {"enter", vgui2::KEY_ENTER},         {"return", vgui2::KEY_ENTER},       {"escape", vgui2::KEY_ESCAPE},
    {"esc", vgui2::KEY_ESCAPE},          {"tab", vgui2::KEY_TAB},            {"space", vgui2::KEY_SPACE},
    {"backspace", vgui2::KEY_BACKSPACE}, {"delete", vgui2::KEY_DELETE},      {"insert", vgui2::KEY_INSERT},
    {"home", vgui2::KEY_HOME},           {"end", vgui2::KEY_END},            {"pageup", vgui2::KEY_PAGEUP},
    {"pagedown", vgui2::KEY_PAGEDOWN},   {"up", vgui2::KEY_UP},              {"down", vgui2::KEY_DOWN},
    {"left", vgui2::KEY_LEFT},           {"right", vgui2::KEY_RIGHT},        {"shift", vgui2::KEY_LSHIFT},
    {"ctrl", vgui2::KEY_LCONTROL},       {"control", vgui2::KEY_LCONTROL},   {"alt", vgui2::KEY_LALT},
    {"cmd", vgui2::KEY_LWIN},            {"win", vgui2::KEY_LWIN},           {"minus", vgui2::KEY_MINUS},
    {"equal", vgui2::KEY_EQUAL},         {"comma", vgui2::KEY_COMMA},        {"period", vgui2::KEY_PERIOD},
    {"slash", vgui2::KEY_SLASH},         {"backslash", vgui2::KEY_BACKSLASH}, {"semicolon", vgui2::KEY_SEMICOLON},
    {"apostrophe", vgui2::KEY_APOSTROPHE}, {"backquote", vgui2::KEY_BACKQUOTE}, {"lbracket", vgui2::KEY_LBRACKET},
    {"rbracket", vgui2::KEY_RBRACKET},
};

bool ParseKey(const std::string& text, vgui2::KeyCode& code) {
    constexpr int FunctionKeyCount = 12;
    const std::string lower = Lower(text);
    if (lower.size() == 1 && lower[0] >= 'a' && lower[0] <= 'z') {
        code = static_cast<vgui2::KeyCode>(vgui2::KEY_A + (lower[0] - 'a'));
        return true;
    }
    if (lower.size() == 1 && lower[0] >= '0' && lower[0] <= '9') {
        code = static_cast<vgui2::KeyCode>(vgui2::KEY_0 + (lower[0] - '0'));
        return true;
    }
    int function = 0;
    if (lower.size() > 1 && lower[0] == 'f' && ParseInt(lower.substr(1), function) && function >= 1 &&
        function <= FunctionKeyCount) {
        code = static_cast<vgui2::KeyCode>(vgui2::KEY_F1 + (function - 1));
        return true;
    }
    for (const KeyName& key : KeyNames) {
        if (lower == key.name) {
            code = key.code;
            return true;
        }
    }
    return false;
}

// One chord such as ctrl+a: every key but the last is held while the last is pressed.
bool ParseChord(const std::string& text, std::vector<vgui2::KeyCode>& keys, std::string& error) {
    for (const std::string& part : Split(text, "+")) {
        vgui2::KeyCode code = vgui2::KEY_NONE;
        if (!ParseKey(Trim(part), code)) {
            error = "unknown key " + Quote(part);
            return false;
        }
        keys.push_back(code);
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Queue

// Failed ends a step like Done; a step that wraps another uses it to tell a failure that was already reported from
// a success.
enum class StepResult { Running, Done, Failed };

struct Step {
    std::string verb;
    // Steps that inject no input finish in the frame they start, so the next step may start in the same frame.
    bool instant = false;
    std::function<StepResult(int frame)> tick;
    int frame = 0;
};

// Marks survive a failure, so a script waiting for its mark still learns that the batch ended.
constexpr char MarkVerb[] = "mark";

std::deque<Step> g_queue;
// Counts toolkit frames. Every line of one inbox batch or console input is queued within one frame.
int g_frame = 0;
// The frame in which a command failed to parse; the rest of that batch is skipped.
int g_failedFrame = -1;
// A running step failed; the steps queued after it are dropped once it finishes.
bool g_failedWhileRunning = false;
bool g_running = false;

void DropQueuedSteps() {
    std::size_t skipped = 0;
    for (auto step = g_queue.begin(); step != g_queue.end();) {
        if (step->verb == MarkVerb) {
            ++step;
            continue;
        }
        step = g_queue.erase(step);
        ++skipped;
    }
    if (skipped > 0) {
        Emit("skipped " + std::to_string(skipped) + " queued command(s) after the failure");
    }
}

void SkipAfterFailure() {
    if (g_running) {
        // The failing step is at the front of the queue and still running; drop the rest when it ends.
        g_failedWhileRunning = true;
        return;
    }
    // A command that failed to parse skips the lines after it; the lines before it do not depend on it.
    g_failedFrame = g_frame;
}

void Enqueue(const std::string& verb, bool instant, std::function<StepResult(int frame)> tick) {
    if (g_failedFrame == g_frame && verb != MarkVerb) {
        Emit("skipped " + verb + " after the failure");
        return;
    }
    g_queue.push_back(Step{verb, instant, std::move(tick), 0});
}

void ReportFailure(const std::string& line) {
    if (g_running || g_queue.empty()) {
        Emit(line);
        SkipAfterFailure();
        return;
    }
    // Earlier commands are still queued, so the failure is reported in its turn, after their results.
    Enqueue("fail", true, [line](int) {
        Emit(line);
        SkipAfterFailure();
        return StepResult::Done;
    });
}

// Keys that automation pressed and has not released yet.
std::vector<vgui2::KeyCode> g_heldKeys;

void PressKey(vgui2::KeyCode key) {
    g_InputInternal->InternalKeyCodePressed(key);
    if (std::find(g_heldKeys.begin(), g_heldKeys.end(), key) == g_heldKeys.end()) {
        g_heldKeys.push_back(key);
    }
}

void ReleaseKey(vgui2::KeyCode key) {
    g_InputInternal->InternalKeyCodeReleased(key);
    g_heldKeys.erase(std::remove(g_heldKeys.begin(), g_heldKeys.end(), key), g_heldKeys.end());
}

void ReleaseHeldInput() {
    if (!g_InputInternal) {
        g_heldKeys.clear();
        return;
    }
    const vgui2::MouseCode buttons[] = {vgui2::MOUSE_LEFT, vgui2::MOUSE_RIGHT, vgui2::MOUSE_MIDDLE};
    for (vgui2::MouseCode button : buttons) {
        if (vgui2::input()->IsMouseDown(button)) {
            g_InputInternal->InternalMouseReleased(button);
        }
    }
    // Release in reverse order of pressing, as a person lets go of a chord.
    while (!g_heldKeys.empty()) {
        ReleaseKey(g_heldKeys.back());
    }
}

void CancelQueue(const std::string& reason) {
    if (g_queue.empty()) {
        return;
    }
    Emit("cancelled " + std::to_string(g_queue.size()) + " queued step(s): " + reason);
    g_queue.clear();
    ReleaseHeldInput();
}

// ---------------------------------------------------------------------------------------------------------------------
// Command argument helpers

// One argument of the running command and where it sits in the raw argument text.
struct Word {
    std::string text;
    std::size_t start = 0;
    std::size_t end = 0;
};

// Copies a double-quoted run that starts at "index" into "out", without its quotes.
void ReadQuoted(const std::string& text, std::size_t& index, std::string& out) {
    ++index;
    while (index < text.size() && text[index] != '"') {
        out += text[index++];
    }
    if (index < text.size()) {
        ++index;
    }
}

// The engine's tokenizer also splits at commas, which points such as @x,y and at=x,y contain, so arguments are read
// from the raw text instead: words end at spaces, and double quotes group a word that has spaces, either the whole
// word ("text=New Game") or the value after its first '=' (to="Options >> OK").
std::vector<Word> CommandWords() {
    std::vector<Word> words;
    const char* raw = Cmd_Args();
    const std::string text = raw ? raw : "";
    std::size_t index = 0;
    while (index < text.size()) {
        if (IsAsciiSpace(text[index])) {
            ++index;
            continue;
        }
        Word word;
        word.start = index;
        if (text[index] == '"') {
            ReadQuoted(text, index, word.text);
        } else {
            std::size_t firstEquals = std::string::npos;
            while (index < text.size() && !IsAsciiSpace(text[index])) {
                if (text[index] == '"' && firstEquals != std::string::npos && index == firstEquals + 1) {
                    ReadQuoted(text, index, word.text);
                    continue;
                }
                if (text[index] == '=' && firstEquals == std::string::npos) {
                    firstEquals = index;
                }
                word.text += text[index++];
            }
        }
        word.end = index;
        words.push_back(std::move(word));
    }
    return words;
}

// Arguments plus the command name, numbered like Cmd_Argc.
int Argc() {
    return static_cast<int>(CommandWords().size()) + 1;
}

// Argument "index", numbered like Cmd_Argv: 0 is the command name.
std::string Argv(int index) {
    if (index == 0) {
        return Cmd_Argv(0);
    }
    const std::vector<Word> words = CommandWords();
    const std::size_t position = static_cast<std::size_t>(index - 1);
    return position < words.size() ? words[position].text : std::string();
}

// The arguments from "first" on as written, for a console command such as vgui_then's, where quotes keep their
// meaning. A single quoted argument loses its quotes.
std::string JoinArguments(int first) {
    const std::vector<Word> words = CommandWords();
    const std::size_t position = static_cast<std::size_t>(first - 1);
    if (position >= words.size()) {
        return std::string();
    }
    if (position + 1 == words.size()) {
        return words[position].text;
    }
    const char* raw = Cmd_Args();
    return Trim(std::string(raw ? raw : "").substr(words[position].start));
}

// The arguments from "first" on as text to type: the words without their grouping quotes, joined by the spaces
// written between them.
std::string FreeText(int first) {
    const std::vector<Word> words = CommandWords();
    const char* raw = Cmd_Args();
    const std::string text = raw ? raw : "";
    const std::size_t firstPosition = static_cast<std::size_t>(first - 1);
    std::string out;
    for (std::size_t position = firstPosition; position < words.size(); ++position) {
        if (position > firstPosition) {
            const Word& previous = words[position - 1];
            out += text.substr(previous.end, words[position].start - previous.end);
        }
        out += words[position].text;
    }
    return out;
}

struct Arguments {
    std::vector<std::string> positional;
    std::vector<std::pair<std::string, std::string>> options;
    std::vector<std::string> flags;

    const std::string* Option(const char* name) const {
        for (const auto& option : options) {
            if (Lower(option.first) == name) {
                return &option.second;
            }
        }
        return nullptr;
    }

    bool Flag(const char* name) const {
        for (const std::string& flag : flags) {
            if (Lower(flag) == name) {
                return true;
            }
        }
        return false;
    }
};

bool Contains(const std::vector<std::string>& names, const std::string& name) {
    for (const std::string& candidate : names) {
        if (candidate == name) {
            return true;
        }
    }
    return false;
}

// Only the named options are read as key=value, so selectors such as text=OK stay positional.
Arguments ReadArguments(const std::vector<std::string>& knownFlags, const std::vector<std::string>& knownOptions) {
    Arguments arguments;
    for (const Word& argument : CommandWords()) {
        const std::string& word = argument.text;
        const std::size_t equals = word.find('=');
        if (Contains(knownFlags, Lower(word))) {
            arguments.flags.push_back(word);
        } else if (equals != std::string::npos && Contains(knownOptions, Lower(word.substr(0, equals)))) {
            arguments.options.emplace_back(word.substr(0, equals), word.substr(equals + 1));
        } else {
            arguments.positional.push_back(word);
        }
    }
    return arguments;
}

bool CheckPositional(const Arguments& arguments, const char* verb, std::size_t minimum, std::size_t maximum) {
    if (arguments.positional.size() < minimum || arguments.positional.size() > maximum) {
        Fail(verb, "unexpected arguments; quote a selector that has spaces, see vgui_help");
        return false;
    }
    return true;
}

bool CheckAvailable(const char* verb) {
    if (!DeveloperEnabled()) {
        Fail(verb, "VGUI automation needs developer 1");
        return false;
    }
    if (!VguiReady()) {
        Fail(verb, "VGUI is not running");
        return false;
    }
    return true;
}

bool ReadTargetOptions(const Arguments& arguments, const char* verb, TargetOptions& options) {
    if (const std::string* item = arguments.Option("item")) {
        if (!ParseInt(*item, options.itemRow)) {
            Fail(verb, "item= needs a row number");
            return false;
        }
        options.hasItem = true;
    }
    if (const std::string* at = arguments.Option("at")) {
        if (!ParsePoint(*at, options.offsetX, options.offsetY)) {
            Fail(verb, "at= needs x,y relative to the element");
            return false;
        }
        options.hasOffset = true;
    }
    return true;
}

bool ReadSelector(const Arguments& arguments, const char* verb, Selector& selector, std::size_t extra = 0) {
    if (arguments.positional.empty()) {
        Fail(verb, "missing selector; see vgui_help");
        return false;
    }
    if (!CheckPositional(arguments, verb, 1 + extra, 1 + extra)) {
        return false;
    }
    std::string error;
    if (!ParseSelector(arguments.positional.front(), selector, error)) {
        Fail(verb, error);
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------------------------------------------------
// Commands

// Roles a person operates with the mouse; dumps say when one of them cannot be reached.
bool IsOperable(const Element& element) {
    static const char* const passiveRoles[] = {"panel", "label", "text", "window", "menu", "progress"};
    for (const char* role : passiveRoles) {
        if (element.role == role) {
            return false;
        }
    }
    return true;
}

// " covered=#id" when another panel takes the mouse everywhere on a visible element, otherwise empty.
std::string CoveredText(const Element& element) {
    if (!element.visible || !element.enabled || !IsOperable(element) || !vgui2::surface()->IsCursorVisible()) {
        return std::string();
    }
    const int wide = element.clipX1 - element.clipX0;
    const int tall = element.clipY1 - element.clipY0;
    const Hit centre = HitTest(element.clipX0 + wide / 2, element.clipY0 + tall / 2);
    if (Receives(centre.panel, element.panel)) {
        return std::string();
    }
    for (int row = 0; row < ProbeGridPoints; ++row) {
        for (int column = 0; column < ProbeGridPoints; ++column) {
            const int x = element.clipX0 + (2 * column + 1) * wide / (2 * ProbeGridPoints);
            const int y = element.clipY0 + (2 * row + 1) * tall / (2 * ProbeGridPoints);
            if (PointHits(x, y, element.panel)) {
                return std::string();
            }
        }
    }
    return " covered=" + HandleText(centre.panel);
}

void PrintElement(const Element& element, int indent, std::size_t maxTextBytes) {
    const std::size_t spaces = static_cast<std::size_t>(indent) * DumpIndentSpaces;
    Emit(std::string(spaces, ' ') + ElementLine(element, maxTextBytes) + CoveredText(element));
    for (const Item& item : element.items) {
        Emit(std::string(spaces + DumpIndentSpaces, ' ') + ItemLine(item));
    }
}

void DumpCommand() {
    const char* verb = "dump";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({"all"}, {});
    if (!CheckPositional(arguments, verb, 0, 1)) {
        return;
    }
    const bool all = arguments.Flag("all");
    Selector scope;
    const bool scoped = !arguments.positional.empty();
    if (scoped) {
        std::string error;
        if (!ParseSelector(arguments.positional.front(), scope, error) || scope.isPoint) {
            Fail(verb, error.empty() ? "a dump scope cannot be a point" : error);
            return;
        }
    }
    Enqueue(verb, true, [all, scoped, scope](int) {
        const Snapshot snapshot = TakeSnapshot();
        std::vector<bool> inScope(snapshot.elements.size(), !scoped);
        if (scoped) {
            Selector everywhere = scope;
            everywhere.byHandle = true;
            for (int match : Resolve(snapshot, everywhere)) {
                inScope[match] = true;
            }
            for (std::size_t index = 0; index < snapshot.elements.size(); ++index) {
                const int parent = snapshot.elements[index].parent;
                if (parent >= 0 && inScope[parent]) {
                    inScope[index] = true;
                }
            }
        }
        int screenWide = 0;
        int screenTall = 0;
        vgui2::surface()->GetScreenSize(screenWide, screenTall);
        int cursorX = 0;
        int cursorY = 0;
        vgui2::input()->GetCursorPos(cursorX, cursorY);
        std::string header = "begin dump screen=" + std::to_string(screenWide) + "x" + std::to_string(screenTall);
        header += " cursor=" + std::to_string(cursorX) + "," + std::to_string(cursorY);
        header += vgui2::surface()->IsCursorVisible() ? " cursorvisible" : " cursorhidden";
        if (g_gameUI.isActive) {
            header += g_gameUI.isActive() ? " gameui=shown" : " gameui=hidden";
        }
        header += " focus=" + HandleText(vgui2::input()->GetFocus());
        header += " hover=" + HandleText(vgui2::input()->GetMouseOver());
        header += " modal=" + HandleText(vgui2::input()->GetAppModalSurface());
        // Visible top-level windows, front first: the first one gets the keyboard and wins overlaps.
        std::string windows;
        vgui2::ISurface* surface = vgui2::surface();
        for (int popup = surface->GetPopupCount() - 1; popup >= 0; --popup) {
            const int index = snapshot.IndexOf(surface->GetPopup(popup));
            if (index >= 0 && snapshot.elements[index].visible) {
                windows += (windows.empty() ? "" : ",") + std::string("#") +
                           std::to_string(snapshot.elements[index].handle);
            }
        }
        header += " windows=" + (windows.empty() ? std::string("none") : windows);
        Emit(header);
        // Indent by the number of listed ancestors, so the tree reads without its many layout-only panels.
        std::vector<int> listedDepth(snapshot.elements.size(), -1);
        int listed = 0;
        for (std::size_t index = 0; index < snapshot.elements.size(); ++index) {
            const Element& element = snapshot.elements[index];
            int depth = 0;
            for (int ancestor = element.parent; ancestor >= 0; ancestor = snapshot.elements[ancestor].parent) {
                if (listedDepth[ancestor] >= 0) {
                    depth = listedDepth[ancestor] + 1;
                    break;
                }
            }
            if (!inScope[index] || (!all && (!element.visible || !IsInteresting(element)))) {
                continue;
            }
            listedDepth[index] = depth;
            PrintElement(element, depth, MaxDumpTextBytes);
            ++listed;
        }
        Emit("end dump listed=" + std::to_string(listed) + " panels=" + std::to_string(snapshot.elements.size()));
        return StepResult::Done;
    });
}

void FindCommand() {
    const char* verb = "find";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({"all"}, {});
    Selector selector;
    if (!ReadSelector(arguments, verb, selector)) {
        return;
    }
    if (selector.isPoint) {
        Fail(verb, "use vgui_info with a point to see what is under it");
        return;
    }
    // "all" also lists hidden matches, such as menu items scrolled out of view.
    selector.byHandle = selector.byHandle || arguments.Flag("all");
    Enqueue(verb, true, [selector](int) {
        const Snapshot snapshot = TakeSnapshot();
        const std::vector<int> matches = Resolve(snapshot, selector);
        for (int match : matches) {
            PrintElement(snapshot.elements[match], 1, MaxDumpTextBytes);
        }
        Emit("ok find matches=" + std::to_string(matches.size()) + " selector=" + Quote(selector.source));
        return StepResult::Done;
    });
}

void InfoCommand() {
    const char* verb = "info";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({}, {});
    Selector selector;
    if (!ReadSelector(arguments, verb, selector)) {
        return;
    }
    Enqueue(verb, true, [selector](int) {
        const Snapshot snapshot = TakeSnapshot();
        int index = -1;
        std::string error;
        if (selector.isPoint) {
            const Hit hit = HitTest(selector.x, selector.y);
            if (!hit.panel) {
                Fail("info", hit.blocked);
                return StepResult::Done;
            }
            index = snapshot.IndexOf(hit.panel);
        } else if (!ResolveOne(snapshot, selector, index, error)) {
            Fail("info", error);
            return StepResult::Done;
        }
        if (index < 0) {
            Fail("info", "the panel is not in the VGUI tree");
            return StepResult::Done;
        }
        const Element& element = snapshot.elements[index];
        PrintElement(element, 1, std::string::npos);
        Emit("  clip=" + std::to_string(element.clipX0) + "," + std::to_string(element.clipY0) + "," +
             std::to_string(element.clipX1) + "," + std::to_string(element.clipY1) +
             " keyboard=" + (element.keyboardInput ? "1" : "0"));
        for (int ancestor = element.parent; ancestor >= 0; ancestor = snapshot.elements[ancestor].parent) {
            const Element& parent = snapshot.elements[ancestor];
            Emit("  in #" + std::to_string(parent.handle) + " " + parent.role + " " + Quote(parent.name) +
                 " class=" + parent.className);
        }
        Target target;
        const Selector reach = selector.isPoint ? selector : HandleSelector(element.handle);
        if (element.visible && ResolveTarget(reach, TargetOptions{}, target, error)) {
            Emit("ok info #" + std::to_string(element.handle) + " clickable at=" + std::to_string(target.x) + "," +
                 std::to_string(target.y));
        } else {
            Emit("ok info #" + std::to_string(element.handle) + " not clickable: " +
                 (element.visible ? error : std::string("not visible")));
        }
        return StepResult::Done;
    });
}

// Where the cursor of a pointer action is; scripts that move it, such as a drag, update it.
struct Pointer {
    int x = 0;
    int y = 0;
};

using PointerScript = std::function<StepResult(int frame, const Target& target, Pointer& pointer)>;

// Moves the cursor to a target and runs a per-frame input script from there.
void EnqueuePointerAction(const char* verb, const Selector& selector, const TargetOptions& options,
                          PointerScript script, std::function<std::string(const Target& target)> describe) {
    struct State {
        Target target;
        Pointer pointer;
    };
    auto state = std::make_shared<State>();
    const std::string verbText = verb;
    Enqueue(verb, false, [=](int frame) {
        if (frame == 0) {
            std::string error;
            if (!ResolveTarget(selector, options, state->target, error)) {
                Fail(verbText, error);
                return StepResult::Done;
            }
            state->pointer = Pointer{state->target.x, state->target.y};
            MoveCursor(state->pointer.x, state->pointer.y);
            return StepResult::Running;
        }
        // Put the cursor back each frame in case the real mouse moved it.
        MoveCursor(state->pointer.x, state->pointer.y);
        const StepResult result = script(frame - 1, state->target, state->pointer);
        if (result == StepResult::Failed) {
            return StepResult::Done;
        }
        if (result == StepResult::Done) {
            Emit("ok " + verbText + " " + state->target.description + " at=" + std::to_string(state->target.x) +
                 "," + std::to_string(state->target.y) + describe(state->target));
        }
        return result;
    });
}

bool ReadButton(const Arguments& arguments, const char* verb, vgui2::MouseCode& button) {
    button = vgui2::MOUSE_LEFT;
    const std::string* name = arguments.Option("button");
    if (!name) {
        return true;
    }
    const std::string lower = Lower(*name);
    if (lower == "left") {
        button = vgui2::MOUSE_LEFT;
    } else if (lower == "right") {
        button = vgui2::MOUSE_RIGHT;
    } else if (lower == "middle") {
        button = vgui2::MOUSE_MIDDLE;
    } else {
        Fail(verb, "button= must be left, right or middle");
        return false;
    }
    return true;
}

void EnqueueClick(const Selector& selector, const TargetOptions& options, vgui2::MouseCode button, bool twice) {
    // Frames after the cursor arrives: press, release, then for a double click press and release again, and
    // one last frame so VGUI handles the release before the step reports.
    EnqueuePointerAction(
        "click", selector, options,
        [button, twice](int frame, const Target&, Pointer&) {
            enum Frame { Press, Release, SecondPress, SecondRelease };
            switch (frame) {
            case Press:
                g_InputInternal->InternalMousePressed(button);
                return StepResult::Running;
            case Release:
                g_InputInternal->InternalMouseReleased(button);
                return StepResult::Running;
            case SecondPress:
                if (twice) {
                    g_InputInternal->InternalMouseDoublePressed(button);
                    return StepResult::Running;
                }
                return StepResult::Done;
            case SecondRelease:
                g_InputInternal->InternalMouseReleased(button);
                return StepResult::Running;
            default:
                return StepResult::Done;
            }
        },
        [button, twice](const Target&) {
            static const char* const ButtonNames[] = {"left", "right", "middle"};
            std::string text = std::string(" button=") + ButtonNames[button];
            if (twice) {
                text += " double";
            }
            return text;
        });
}

void ClickCommand() {
    const char* verb = "click";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({"double"}, {"button", "item", "at"});
    Selector selector;
    TargetOptions options;
    vgui2::MouseCode button = vgui2::MOUSE_LEFT;
    if (!ReadSelector(arguments, verb, selector) || !ReadTargetOptions(arguments, verb, options) ||
        !ReadButton(arguments, verb, button)) {
        return;
    }
    EnqueueClick(selector, options, button, arguments.Flag("double"));
}

void HoverCommand() {
    const char* verb = "hover";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({}, {"item", "at"});
    Selector selector;
    TargetOptions options;
    if (!ReadSelector(arguments, verb, selector) || !ReadTargetOptions(arguments, verb, options)) {
        return;
    }
    EnqueuePointerAction(
        verb, selector, options, [](int, const Target&, Pointer&) { return StepResult::Done; },
        [](const Target&) { return std::string(); });
}

void ScrollCommand() {
    const char* verb = "scroll";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({}, {"item", "at"});
    Selector selector;
    TargetOptions options;
    int steps = 0;
    if (!ReadSelector(arguments, verb, selector, 1) || !ReadTargetOptions(arguments, verb, options)) {
        return;
    }
    if (!ParseInt(arguments.positional[1], steps) || steps == 0 ||
        std::abs(steps) > MaxScrollSteps) {
        Fail(verb, "needs a step count: positive scrolls up, negative scrolls down, at most " +
                       std::to_string(MaxScrollSteps));
        return;
    }
    // One wheel notch per frame, like a person turning the wheel.
    EnqueuePointerAction(
        verb, selector, options,
        [steps](int frame, const Target&, Pointer&) {
            if (frame >= std::abs(steps)) {
                return StepResult::Done;
            }
            g_InputInternal->InternalMouseWheeled(steps > 0 ? 1 : -1);
            return StepResult::Running;
        },
        [steps](const Target&) { return " steps=" + std::to_string(steps); });
}

void DragCommand() {
    const char* verb = "drag";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({}, {"button", "item", "at", "by", "to"});
    Selector selector;
    TargetOptions options;
    vgui2::MouseCode button = vgui2::MOUSE_LEFT;
    if (!ReadSelector(arguments, verb, selector) || !ReadTargetOptions(arguments, verb, options) ||
        !ReadButton(arguments, verb, button)) {
        return;
    }
    const std::string* by = arguments.Option("by");
    const std::string* to = arguments.Option("to");
    int deltaX = 0;
    int deltaY = 0;
    Selector destination;
    if (by) {
        if (!ParsePoint(*by, deltaX, deltaY)) {
            Fail(verb, "by= needs <dx>,<dy>");
            return;
        }
    } else if (to) {
        std::string error;
        if (!ParseSelector(*to, destination, error)) {
            Fail(verb, error);
            return;
        }
    } else {
        Fail(verb, "needs by=<dx>,<dy> or to=<selector>");
        return;
    }
    const bool relative = by != nullptr;
    struct State {
        int endX = 0;
        int endY = 0;
    };
    auto state = std::make_shared<State>();
    EnqueuePointerAction(
        verb, selector, options,
        [=](int frame, const Target& start, Pointer& pointer) {
            enum Frame { Press, FirstMove };
            if (frame == Press) {
                if (relative) {
                    state->endX = start.x + deltaX;
                    state->endY = start.y + deltaY;
                } else {
                    Target end;
                    std::string error;
                    if (!ResolveTarget(destination, TargetOptions{}, end, error)) {
                        Fail("drag", "destination: " + error);
                        return StepResult::Failed;
                    }
                    state->endX = end.x;
                    state->endY = end.y;
                }
                g_InputInternal->InternalMousePressed(button);
                return StepResult::Running;
            }
            const int move = frame - FirstMove + 1;
            if (move <= DragMoveFrames) {
                pointer.x = start.x + (state->endX - start.x) * move / DragMoveFrames;
                pointer.y = start.y + (state->endY - start.y) * move / DragMoveFrames;
                MoveCursor(pointer.x, pointer.y);
                return StepResult::Running;
            }
            if (move == DragMoveFrames + 1) {
                g_InputInternal->InternalMouseReleased(button);
                return StepResult::Running;
            }
            return StepResult::Done;
        },
        [state](const Target&) {
            return " to=" + std::to_string(state->endX) + "," + std::to_string(state->endY);
        });
}

void EnqueueKeys(const std::vector<std::vector<vgui2::KeyCode>>& chords, const std::string& description) {
    Enqueue("key", false, [chords, description](int frame) {
        // Even frames press a chord, odd frames release it, so each key is down for one VGUI frame.
        const std::size_t chord = static_cast<std::size_t>(frame / 2);
        if (chord >= chords.size()) {
            Emit("ok key " + description + " focus=" + HandleText(vgui2::input()->GetFocus()));
            return StepResult::Done;
        }
        const std::vector<vgui2::KeyCode>& keys = chords[chord];
        if (frame % 2 == 0) {
            // On the first key press of a frame, vgui2 matches shift, ctrl and alt to the physical keyboard, which
            // would release an injected modifier before the chord's last key arrives. Pressing the first key of a
            // chord early lets that check run, so the presses below hold.
            if (keys.size() > 1) {
                PressKey(keys.front());
            }
            for (vgui2::KeyCode key : keys) {
                PressKey(key);
                g_InputInternal->InternalKeyCodeTyped(key);
            }
        } else {
            for (auto key = keys.rbegin(); key != keys.rend(); ++key) {
                ReleaseKey(*key);
            }
        }
        return StepResult::Running;
    });
}

void KeyCommand() {
    const char* verb = "key";
    if (!CheckAvailable(verb)) {
        return;
    }
    if (Argc() < 2) {
        Fail(verb, "needs keys such as enter, tab, ctrl+a or down");
        return;
    }
    std::vector<std::vector<vgui2::KeyCode>> chords;
    for (const Word& word : CommandWords()) {
        std::vector<vgui2::KeyCode> keys;
        std::string error;
        if (!ParseChord(word.text, keys, error)) {
            Fail(verb, error);
            return;
        }
        chords.push_back(std::move(keys));
    }
    EnqueueKeys(chords, JoinArguments(1));
}

void EnqueueTyping(const std::string& text) {
    const std::wstring characters = FromUtf8(text);
    Enqueue("type", false, [characters, text](int frame) {
        if (frame == 0) {
            for (wchar_t character : characters) {
                g_InputInternal->InternalKeyTyped(character);
            }
            return StepResult::Running;
        }
        Emit("ok type " + Quote(text) + " focus=" + HandleText(vgui2::input()->GetFocus()));
        return StepResult::Done;
    });
}

void TypeCommand() {
    const char* verb = "type";
    if (!CheckAvailable(verb)) {
        return;
    }
    if (Argc() < 2) {
        Fail(verb, "needs text");
        return;
    }
    EnqueueTyping(FreeText(1));
}

void SetTextCommand() {
    const char* verb = "settext";
    if (!CheckAvailable(verb)) {
        return;
    }
    if (Argc() < 3) {
        Fail(verb, "needs a selector and the text");
        return;
    }
    Selector selector;
    std::string error;
    if (!ParseSelector(Argv(1), selector, error)) {
        Fail(verb, error);
        return;
    }
    // What a person does: click into the field, select everything, type over it.
    EnqueueClick(selector, TargetOptions{}, vgui2::MOUSE_LEFT, false);
    EnqueueKeys({{vgui2::KEY_LCONTROL, vgui2::KEY_A}}, "ctrl+a");
    EnqueueTyping(FreeText(2));
}

void FocusCommand() {
    const char* verb = "focus";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({}, {});
    Selector selector;
    if (!ReadSelector(arguments, verb, selector)) {
        return;
    }
    Enqueue(verb, false, [selector](int frame) {
        if (frame == 0) {
            const Snapshot snapshot = TakeSnapshot();
            int index = -1;
            std::string error;
            if (selector.isPoint || !ResolveOne(snapshot, selector, index, error)) {
                Fail("focus", selector.isPoint ? "focus needs an element, not a point" : error);
                return StepResult::Done;
            }
            vgui2::ipanel()->RequestFocus(snapshot.elements[index].panel, 0);
            return StepResult::Running;
        }
        Emit("ok focus focus=" + HandleText(vgui2::input()->GetFocus()));
        return StepResult::Done;
    });
}

void SendCommand() {
    const char* verb = "send";
    if (!CheckAvailable(verb)) {
        return;
    }
    if (Argc() < 3) {
        Fail(verb, "needs a selector, a message name and optional key=value parameters");
        return;
    }
    Selector selector;
    std::string error;
    if (!ParseSelector(Argv(1), selector, error) || selector.isPoint) {
        Fail(verb, error.empty() ? "send needs an element, not a point" : error);
        return;
    }
    const std::vector<Word> words = CommandWords();
    const std::string message = words[1].text;
    std::vector<std::pair<std::string, std::string>> parameters;
    for (std::size_t index = 2; index < words.size(); ++index) {
        const std::string& word = words[index].text;
        const std::size_t equals = word.find('=');
        if (equals == std::string::npos || equals == 0) {
            Fail(verb, "parameter " + Quote(word) + " is not key=value");
            return;
        }
        parameters.emplace_back(word.substr(0, equals), word.substr(equals + 1));
    }
    Enqueue(verb, false, [selector, message, parameters](int frame) {
        if (frame == 0) {
            const Snapshot snapshot = TakeSnapshot();
            int index = -1;
            std::string resolveError;
            if (!ResolveOne(snapshot, selector, index, resolveError)) {
                Fail("send", resolveError);
                return StepResult::Done;
            }
            KeyValues* keyValues = new KeyValues(message.c_str());
            for (const auto& parameter : parameters) {
                int number = 0;
                if (ParseInt(parameter.second, number)) {
                    keyValues->SetInt(parameter.first.c_str(), number);
                } else {
                    keyValues->SetString(parameter.first.c_str(), parameter.second.c_str());
                }
            }
            vgui2::ivgui()->PostMessage(snapshot.elements[index].panel, keyValues, 0, 0.0f);
            Emit("ok send " + message + " to #" + std::to_string(snapshot.elements[index].handle));
            return StepResult::Running;
        }
        return StepResult::Done;
    });
}

void WaitCommand() {
    const char* verb = "wait";
    if (!CheckAvailable(verb)) {
        return;
    }
    double seconds = 0.0;
    if (Argc() != 2 || !ParseDouble(Argv(1), seconds) || seconds < 0.0) {
        Fail(verb, "needs a number of seconds");
        return;
    }
    auto until = std::make_shared<double>(0.0);
    Enqueue(verb, false, [seconds, until](int frame) {
        const double now = Sys_FloatTime();
        if (frame == 0) {
            *until = now + seconds;
        }
        if (now < *until) {
            return StepResult::Running;
        }
        Emit("ok wait " + SecondsText(seconds));
        return StepResult::Done;
    });
}

void WaitForCommand() {
    const char* verb = "waitfor";
    if (!CheckAvailable(verb)) {
        return;
    }
    const Arguments arguments = ReadArguments({"gone"}, {"timeout"});
    Selector selector;
    if (!ReadSelector(arguments, verb, selector)) {
        return;
    }
    if (selector.isPoint) {
        Fail(verb, "waitfor needs an element, not a point");
        return;
    }
    double timeout = DefaultWaitTimeoutSeconds;
    if (const std::string* text = arguments.Option("timeout")) {
        if (!ParseDouble(*text, timeout) || timeout < 0.0) {
            Fail(verb, "timeout= needs seconds");
            return;
        }
    }
    const bool gone = arguments.Flag("gone");
    struct State {
        double deadline = 0.0;
        double nextPoll = 0.0;
    };
    auto state = std::make_shared<State>();
    Enqueue(verb, false, [selector, timeout, gone, state](int frame) {
        const double now = Sys_FloatTime();
        if (frame == 0) {
            state->deadline = now + timeout;
        }
        if (now < state->nextPoll) {
            return StepResult::Running;
        }
        state->nextPoll = now + WaitPollSeconds;
        const Snapshot snapshot = TakeSnapshot();
        const std::vector<int> matches = Resolve(snapshot, selector);
        const bool satisfied = gone ? matches.empty() : !matches.empty();
        if (satisfied) {
            std::string line = "ok waitfor " + Quote(selector.source) + (gone ? " gone" : "");
            if (!gone) {
                line += " found #" + std::to_string(snapshot.elements[matches.front()].handle);
                if (matches.size() > 1) {
                    line += " and " + std::to_string(matches.size() - 1) + " more";
                }
            }
            Emit(line);
            return StepResult::Done;
        }
        if (now >= state->deadline) {
            Fail("waitfor", "timed out after " + SecondsText(timeout) + " waiting for " +
                                Quote(selector.source) + (gone ? " to go away" : ""));
            return StepResult::Done;
        }
        return StepResult::Running;
    });
}

void MarkCommand() {
    if (!CheckAvailable("mark")) {
        return;
    }
    const std::string token = JoinArguments(1);
    Enqueue(MarkVerb, true, [token](int) {
        Emit("mark " + token);
        return StepResult::Done;
    });
}

void ThenCommand() {
    const char* verb = "then";
    if (!CheckAvailable(verb)) {
        return;
    }
    if (Argc() < 2) {
        Fail(verb, "needs a console command");
        return;
    }
    const std::string command = JoinArguments(1);
    auto ticket = std::make_shared<int>(0);
    Enqueue(verb, false, [command, ticket](int frame) {
        if (frame == 0) {
            // The engine runs the command buffer later in the frame. A completion command queued behind the console
            // command tells this step when it has run, even if the command itself waits.
            *ticket = ++g_thenIssued;
            if (!AddConsoleText(command + "\n" + ThenDoneCommand + " " + std::to_string(*ticket) + "\n")) {
                Fail("then", "the console command buffer is full; the command was not run");
                return StepResult::Done;
            }
            return StepResult::Running;
        }
        if (g_thenCompleted < *ticket) {
            return StepResult::Running;
        }
        Emit("ok then " + Quote(command));
        return StepResult::Done;
    });
}

// Runs after a vgui_then console command; see ThenCommand.
void ThenDoneCommand_f() {
    int ticket = 0;
    if (ParseInt(Argv(1), ticket) && ticket > g_thenCompleted) {
        g_thenCompleted = ticket;
    }
}

void GameUICommand() {
    const char* verb = "gameui";
    if (!CheckAvailable(verb)) {
        return;
    }
    const std::string action = Argc() == 2 ? Lower(Argv(1)) : std::string();
    if (action != "show" && action != "hide") {
        Fail(verb, "needs show or hide");
        return;
    }
    Enqueue(verb, false, [action](int frame) {
        if (frame == 0) {
            if (action == "show" && g_gameUI.activate) {
                g_gameUI.activate();
            } else if (action == "hide" && g_gameUI.hide) {
                g_gameUI.hide();
            }
            return StepResult::Running;
        }
        Emit("ok gameui " + action);
        return StepResult::Done;
    });
}

void CancelCommand() {
    if (g_queue.empty()) {
        Emit("ok cancel nothing queued");
        return;
    }
    CancelQueue("vgui_cancel");
}

void HelpCommand() {
    static const char* const lines[] = {
        "VGUI automation (needs developer 1). Commands run in order, one input step per frame.",
        "Each command ends with a line \"[vgui] ok <verb> ...\" or \"[vgui] fail <verb>: <reason>\".",
        "  vgui_dump [all] [<selector>]        list visible readable/operable elements (all: every panel)",
        "  vgui_find [all] <selector>          list visible matches (all: hidden ones too)",
        "  vgui_info <selector|@x,y>           details of one element and whether the mouse can reach it",
        "  vgui_click <target> [button=left|right|middle] [double] [item=<row>] [at=<x>,<y>]",
        "  vgui_hover <target> [item=<row>] [at=<x>,<y>]",
        "  vgui_scroll <target> <steps>        mouse wheel over the target; positive scrolls up",
        "  vgui_drag <target> by=<dx>,<dy> | to=<target>",
        "  vgui_key <key|chord>...             e.g. enter, tab, down, ctrl+a",
        "  vgui_type <text>                    type into the focused element",
        "  vgui_settext <selector> <text>      click the field, select all and type",
        "  vgui_focus <selector>               give keyboard focus without clicking",
        "  vgui_send <selector> <message> [key=value]...   post a VGUI message",
        "  vgui_wait <seconds>, vgui_waitfor <selector> [timeout=<s>] [gone]",
        "  vgui_gameui show|hide, vgui_then <console command>, vgui_mark <token>, vgui_cancel",
        "Selectors: #<id> | @x,y | <name glob> | <path/with/**/globs> | text=<exact> | text~<part> |",
        "  role=<role> | class=<glob> | name=<glob> | <field>=<glob> such as checked=1 or command=OK;",
        "  join with & (all must match), >> (inside). Quote a selector that has spaces, or an option value",
        "  as in to=\"A >> B\". A backslash makes the next character literal, as in text=Q\\&A.",
        "  A panel without a name goes by its class name.",
        "A failed command skips the commands queued after it in the same batch.",
    };
    for (const char* line : lines) {
        Emit(line);
    }
}

// ---------------------------------------------------------------------------------------------------------------------
// Inbox

// Opens the results log, which also starts inbox polling. A script may create the directory after the game starts,
// so a failure is reported once and retried on later polls.
bool OpenResults() {
    if (g_results) {
        return true;
    }
    const std::string resultsPath = g_automationDirectory + "/" + ResultsFileName;
    g_results = std::fopen(resultsPath.c_str(), "a");
    if (!g_results) {
        if (!g_reportedResultsFailure) {
            Con_Printf("%sfail automation: cannot open %s; retrying until the directory exists\n", LinePrefix,
                       resultsPath.c_str());
            g_reportedResultsFailure = true;
        }
        return false;
    }
    g_inboxPath = g_automationDirectory + "/" + InboxFileName;
    Emit("automation inbox " + Quote(g_inboxPath) + " results " + Quote(resultsPath));
    return true;
}

void OpenInbox() {
    const int parameter = COM_CheckParm(AutomationParameter);
    if (parameter <= 0 || parameter + 1 >= com_argc || !com_argv[parameter + 1] || com_argv[parameter + 1][0] == '-') {
        return;
    }
    std::string directory = com_argv[parameter + 1];
    while (!directory.empty() && (directory.back() == '/' || directory.back() == '\\')) {
        directory.pop_back();
    }
    g_automationDirectory = directory;
    OpenResults();
}

void PollInbox() {
    if (g_automationDirectory.empty()) {
        return;
    }
    const double now = Sys_FloatTime();
    if (now < g_nextInboxPoll) {
        return;
    }
    g_nextInboxPoll = now + InboxPollSeconds;
    if (!OpenResults()) {
        return;
    }
    std::FILE* file = std::fopen(g_inboxPath.c_str(), "rb");
    if (!file) {
        g_reportedInboxWaiting = false;
        return;
    }
    if (!DeveloperEnabled()) {
        std::fclose(file);
        if (!g_reportedInboxWaiting) {
            Emit("fail automation: commands are waiting in the inbox; set developer 1 to run them");
            g_reportedInboxWaiting = true;
        }
        return;
    }
    std::string text;
    char buffer[InboxReadChunkBytes];
    std::size_t read = 0;
    // Reading stops once the text passes the limit, so any oversized file is detected and rejected whole.
    while (text.size() <= MaxInboxBytes && (read = std::fread(buffer, 1, sizeof(buffer), file)) > 0) {
        text.append(buffer, read);
    }
    std::fclose(file);
    std::remove(g_inboxPath.c_str());
    if (text.size() > MaxInboxBytes) {
        Emit("fail automation: inbox file is larger than " + std::to_string(MaxInboxBytes) + " bytes");
        return;
    }
    if (LongestCommandBytes(text) > MaxCommandLineBytes) {
        Emit("fail automation: the inbox has a command longer than " + std::to_string(MaxCommandLineBytes) +
             " bytes, which the console would cut short; nothing in it was run");
        return;
    }
    if (!AddConsoleText(text + "\n")) {
        Emit("fail automation: the console command buffer is full; nothing in the inbox was run");
    }
}

struct CommandEntry {
    const char* name;
    xcommand_t function;
};

} // namespace

void Init(const GameUIControl& gameUI) {
    g_gameUI = gameUI;
    if (g_registered) {
        return;
    }
    g_registered = true;
    static const CommandEntry commands[] = {
        {"vgui_help", HelpCommand},       {"vgui_dump", DumpCommand},         {"vgui_find", FindCommand},
        {"vgui_info", InfoCommand},       {"vgui_click", ClickCommand},       {"vgui_hover", HoverCommand},
        {"vgui_scroll", ScrollCommand},   {"vgui_drag", DragCommand},         {"vgui_key", KeyCommand},
        {"vgui_type", TypeCommand},       {"vgui_settext", SetTextCommand},   {"vgui_focus", FocusCommand},
        {"vgui_send", SendCommand},       {"vgui_wait", WaitCommand},         {"vgui_waitfor", WaitForCommand},
        {"vgui_mark", MarkCommand},       {"vgui_then", ThenCommand},         {"vgui_gameui", GameUICommand},
        {"vgui_cancel", CancelCommand},     {ThenDoneCommand, ThenDoneCommand_f},
    };
    for (const CommandEntry& command : commands) {
        // Servers cannot stuff these commands into a client.
        Cmd_AddCommandWithFlags(const_cast<char*>(command.name), command.function, CMD_FLAG_PRIVILEGED);
    }
    OpenInbox();
}

void Frame() {
    ++g_frame;
    PollInbox();
    if (g_queue.empty()) {
        return;
    }
    if (!DeveloperEnabled()) {
        CancelQueue("developer is no longer 1");
        return;
    }
    while (!g_queue.empty()) {
        Step& step = g_queue.front();
        const bool instant = step.instant;
        g_running = true;
        const StepResult result = step.tick(step.frame++);
        g_running = false;
        if (result == StepResult::Running) {
            return;
        }
        g_queue.pop_front();
        if (g_failedWhileRunning) {
            g_failedWhileRunning = false;
            DropQueuedSteps();
        }
        if (!instant) {
            return;
        }
    }
}

bool GetCursorOverride(int& x, int& y) {
    if (!g_cursor.active) {
        return false;
    }
    x = g_cursor.x;
    y = g_cursor.y;
    return true;
}

void OnRealMouseMotion() {
    g_cursor.active = false;
}

} // namespace cse::vgui_automation

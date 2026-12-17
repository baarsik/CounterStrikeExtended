// The chat as a VGUI2 window. Adapted from the chat window of Shadow's custom client
// (reBlackShadow/Shadows-CS1.6-CustomClient), which is built on the same GoldSrc SDK.
//
// A key bound to "messagemode" (say), "messagemode2" (say_team) or "messagemode <command>" opens this window over
// the chat area instead of the engine's one-line prompt:
//   - the last ChatWindowHistoryLines chat lines in their on-screen colors: mouse wheel and scroll bar, mouse
//     selection, Ctrl+C (Cmd+C on macOS) and the stock Copy menu on right click
//   - a text entry with the usual editing keys, the clipboard and the stock Cut / Copy / Paste menu
//   - Up and Down recall what was sent before, Enter sends and Escape closes
// What is sent matches the engine prompt: <say|say_team|command> "<text>", with ';' turned into ',' and at most
// KEY_CHAT_BUFFER_BYTES - 1 bytes. While the window is closed the HUD chat lines show as before.
// SmokedGlass.h comes first, like in the other controls: it declares the VGUI interfaces with the Windows
// CreateFont/GetClassName macros removed, before hud.h brings in windows.h.
#include "SmokedGlass.h"
#include "hud.h"
#include "cl_util.h"
#include "keydefs.h"
#include "chatwindow.h"

#include "EditablePanel.h"
#include "RichText.h"
#include "ScrollBar.h"
#include "TextEntry.h"
#include "game_controls/iviewport.h"
#include "vgui/IInput.h"
#include "vgui/ILocalize.h"
#include "vgui/IPanel.h"
#include "vgui/IScheme.h"
#include "vgui/ISurface.h"
#include "vgui/KeyCode.h"
#include "vgui_controls/Controls.h"

#include <cstdio>
#include <cstring>
#include <deque>
#include <iterator>
#include <string>
#include <vector>

// windows.h renames PlaySound; the VGUI surface member keeps its name.
#undef PlaySound

namespace {

// The engine prompt's buffer (KEY_CHAT_BUFFER_BYTES in engine/keys.h) holds 119 bytes and the terminator.
constexpr int MaximumChatBytes = 119;
// UTF-8 encodes one UTF-16 or UTF-32 code unit in at most four bytes.
constexpr int MaximumUtf8BytesPerCharacter = 4;
constexpr int MaximumSentLines = 32;
constexpr int VisibleHistoryLines = 9;
constexpr int MessageTypeBytes = 64;
constexpr int PromptCharacters = 80;
// The typed character of the key that opened the window arrives as text right after the key press.
constexpr double OpeningCharacterWindowSeconds = 0.15;
// Escape reaches both the text entry and the engine; either may see it first.
constexpr double EscapeEchoSeconds = 0.25;
// The rich text needs a layout pass before it can scroll to newly added text.
constexpr int ScrollToEndPasses = 2;
constexpr int ScreenMargin = 10;
constexpr int MinimumWindowWidth = 360;
constexpr float WindowWidthFraction = 0.45f;
constexpr int FallbackFontTall = 14;
constexpr int MinimumPadding = 4;
constexpr int PaddingFontDivisor = 3;
// The HUD chat sits this many HUD number heights above the bottom edge (CHudSayText::GetTextPrintY).
constexpr float HudChatBottomInFontHeights = 2.75f;
constexpr int SpectatorBarGap = 4;
constexpr int MinimumScrollBarWidth = 22;
constexpr int Utf8ContinuationMask = 0xC0;
constexpr int Utf8ContinuationBits = 0x80;
constexpr int FirstPrintableCharacter = 32;
constexpr int MaximumColorComponent = 255;
// The engine's default con_color.
constexpr int DefaultChatRed = 255;
constexpr int DefaultChatGreen = 180;
constexpr int DefaultChatBlue = 30;
constexpr int PanelSearchDepth = 64;

const Color WindowFill{0, 0, 0, 150};
const Color WindowEdge{255, 255, 255, 30};
const Color EntryFill{0, 0, 0, 120};
const Color EntryEdge{255, 255, 255, 45};
const Color EntryText{255, 255, 255, 255};
const Color Clear{0, 0, 0, 0};

struct ChatSegment {
    int start;
    int length;
    Color color;
};

struct ChatLine {
    std::wstring text;
    std::vector<ChatSegment> segments;
};

std::deque<ChatLine> history;
ChatLine building;
bool buildingLine = false;
std::vector<std::wstring> sentLines;
cvar_t* hudChatWindow = nullptr;
cvar_t* conColor = nullptr;
double escapeCloseTime = -1.0;

Color ChatTextColor() {
    int red = DefaultChatRed;
    int green = DefaultChatGreen;
    int blue = DefaultChatBlue;
    if (!conColor) {
        conColor = gEngfuncs.pfnGetCvarPointer("con_color");
    }
    if (conColor && conColor->string && std::sscanf(conColor->string, "%i %i %i", &red, &green, &blue) != 3) {
        red = 0;
        green = 0;
        blue = 0;
    }
    return Color(red, green, blue, MaximumColorComponent);
}

// The HUD chat's font (CHudVGUI2Print), so the window's text matches the chat lines.
vgui2::HFont ChatFont() {
    vgui2::IScheme* scheme = vgui2::scheme()->GetIScheme(vgui2::scheme()->GetDefaultScheme());
    return scheme ? scheme->GetFont("EngineFont", true) : 0;
}

// The bytes one UTF-16 or UTF-32 code unit takes in UTF-8; each half of a surrogate pair counts half of its four.
int Utf8Bytes(wchar_t character) {
    constexpr unsigned long OneByteLimit = 0x80;
    constexpr unsigned long TwoByteLimit = 0x800;
    constexpr unsigned long FirstSurrogate = 0xD800;
    constexpr unsigned long LastSurrogate = 0xDFFF;
    constexpr unsigned long ThreeByteLimit = 0x10000;
    constexpr int SurrogateHalfBytes = 2;
    const unsigned long code = static_cast<unsigned long>(character);
    if (code < OneByteLimit) {
        return 1;
    }
    if (code < TwoByteLimit) {
        return 2;
    }
    if (code >= FirstSurrogate && code <= LastSurrogate) {
        return SurrogateHalfBytes;
    }
    return code < ThreeByteLimit ? 3 : MaximumUtf8BytesPerCharacter;
}

bool ShortcutModifierDown() {
    const bool control = vgui2::input()->IsKeyDown(vgui2::KEY_LCONTROL) ||
        vgui2::input()->IsKeyDown(vgui2::KEY_RCONTROL);
#if defined(__APPLE__)
    return control || vgui2::input()->IsKeyDown(vgui2::KEY_LWIN) || vgui2::input()->IsKeyDown(vgui2::KEY_RWIN);
#else
    return control;
#endif
}

// One of the engine's top-level panels ("BaseGameUIPanel" holds the main menu and console).
vgui2::VPANEL FindEnginePanel(const char* name) {
    const vgui2::VPANEL root = vgui2::surface()->GetEmbeddedPanel();
    if (!root) {
        return 0;
    }
    const int count = vgui2::ipanel()->GetChildCount(root);
    for (int index = 0; index < count; ++index) {
        const vgui2::VPANEL child = vgui2::ipanel()->GetChild(root, index);
        const char* childName = child ? vgui2::ipanel()->GetName(child) : nullptr;
        if (childName && !std::strcmp(childName, name)) {
            return child;
        }
    }
    return 0;
}

bool GameMenuVisible() {
    const vgui2::VPANEL menu = FindEnginePanel("BaseGameUIPanel");
    return menu && vgui2::ipanel()->IsVisible(menu);
}

// The client's top panel, shown whenever the game is. The viewport's menu panel is hidden unless a team or buy
// menu is open, so a window under it would never be drawn.
vgui2::VPANEL ChatParentPanel() {
    if (const vgui2::VPANEL client = FindEnginePanel("BaseClientPanel")) {
        return client;
    }
    if (gViewPortInterface) {
        const vgui2::VPANEL menuPanel = gViewPortInterface->GetViewPortPanel();
        const vgui2::VPANEL parent = menuPanel ? vgui2::ipanel()->GetParent(menuPanel) : 0;
        return parent ? parent : menuPanel;
    }
    return 0;
}

// The panel and every panel above it are visible, so it is really drawn.
bool PanelFullyVisible(vgui2::VPANEL panel) {
    for (int depth = 0; panel && depth < PanelSearchDepth; ++depth) {
        if (!vgui2::ipanel()->IsVisible(panel)) {
            return false;
        }
        panel = vgui2::ipanel()->GetParent(panel);
    }
    return true;
}

// "messagemode amx_chat" -> "messagemode", "amx_chat". Bindings of several commands stay with the engine.
bool ParseBinding(const char* binding, char* command, int commandSize, char* argument, int argumentSize) {
    command[0] = 0;
    argument[0] = 0;
    if (!binding || std::strchr(binding, ';') || std::strchr(binding, '\n')) {
        return false;
    }
    const char* scan = binding;
    char* outputs[] = {command, argument};
    const int sizes[] = {commandSize, argumentSize};
    for (size_t token = 0; token < std::size(outputs); ++token) {
        while (*scan == ' ' || *scan == '\t') {
            ++scan;
        }
        int length = 0;
        const bool quoted = *scan == '"';
        if (quoted) {
            ++scan;
        }
        while (*scan && (quoted ? *scan != '"' : *scan != ' ' && *scan != '\t')) {
            if (length < sizes[token] - 1) {
                outputs[token][length++] = *scan;
            }
            ++scan;
        }
        if (quoted && *scan == '"') {
            ++scan;
        }
        outputs[token][length] = 0;
    }
    return command[0] != 0;
}

class ChatWindow;

// The history: rich text in the chat font without a box of its own (the window draws one).
class ChatHistory : public vgui2::RichText {
    using BaseClass = vgui2::RichText;

public:
    ChatHistory(vgui2::Panel* parent, ChatWindow* window)
        : vgui2::RichText(parent, "ChatHistory", false), window_(window) {
        SetVerticalScrollbar(true);
    }

    void ApplySchemeSettings(vgui2::IScheme* scheme) override;
    void OnKeyCodeTyped(vgui2::KeyCode code) override;
    void OnKeyTyped(wchar_t character) override;

    // The stock 18 pixel scroll bar is hard to grab at high resolutions; Smoked glass scales its own. Applying the
    // scheme resets the width, so this runs after it as well as after a new layout.
    void ApplyScrollBarWidth() {
        if (cse::ui::ControlsSmokedGlass()) {
            return;
        }
        constexpr int ScrollBarFontNumerator = 4;
        constexpr int ScrollBarFontDenominator = 3;
        const vgui2::HFont font = ChatFont();
        const int textTall = font ? vgui2::surface()->GetFontTall(font) : FallbackFontTall;
        const int scrollWidth = textTall * ScrollBarFontNumerator / ScrollBarFontDenominator;
        SetScrollBarSize(scrollWidth > MinimumScrollBarWidth ? scrollWidth : MinimumScrollBarWidth);
    }

private:
    ChatWindow* window_;
};

class ChatEntry : public vgui2::TextEntry {
    using BaseClass = vgui2::TextEntry;

public:
    ChatEntry(vgui2::Panel* parent, ChatWindow* window) : vgui2::TextEntry(parent, "ChatEntry"), window_(window) {
        SetAllowNonAsciiCharacters(true);
        SetMaximumCharCount(MaximumChatBytes);
        SetMultiline(false);
        SetCatchEnterKey(false);
    }

    void ApplySchemeSettings(vgui2::IScheme* scheme) override {
        BaseClass::ApplySchemeSettings(scheme);
        if (const vgui2::HFont font = ChatFont()) {
            SetFont(font);
        }
        SetFgColor(EntryText);
        SetBgColor(Clear);
        SetBorder(nullptr);
        SetPaintBorderEnabled(false);
    }

    void InsertChar(wchar_t character) override;
    void OnKeyCodePressed(vgui2::KeyCode code) override;
    void OnKeyCodeTyped(vgui2::KeyCode code) override;
    void OnKeyTyped(wchar_t character) override;

private:
    ChatWindow* window_;
};

class ChatWindow : public vgui2::EditablePanel {
    using BaseClass = vgui2::EditablePanel;

public:
    ChatWindow() : vgui2::EditablePanel(nullptr, "ChatWindow") {
        history_ = new ChatHistory(this, this);
        entry_ = new ChatEntry(this, this);
        SetPaintBorderEnabled(false);
        SetVisible(false);
    }

    // messageType: "say", "say_team" or the command of a "messagemode <command>" binding.
    void Open(const char* messageType, int keynum) {
        std::snprintf(messageType_, sizeof(messageType_), "%s", messageType);
        SetPrompt();
        openKey_ = keynum;
        openTime_ = gEngfuncs.GetAbsoluteTime();
        swallowedOpeningCharacter_ = false;
        recall_ = -1;
        draft_.clear();
        if (const vgui2::VPANEL parent = ChatParentPanel()) {
            SetParent(parent);
        }
        // Fonts and colors again: the resolution, style or con_color may have changed since the last time.
        InvalidateLayout(false, true);
        LayoutForScreen();
        Rebuild();
        entry_->SetText(L"");
        SetVisible(true);
        MoveToFront();
        entry_->RequestFocus(0);
    }

    void Close(bool byEscape) {
        if (!IsVisible()) {
            return;
        }
        entry_->SetText(L"");
        SetVisible(false);
        if (byEscape) {
            escapeCloseTime = gEngfuncs.GetAbsoluteTime();
        }
    }

    void Send() {
        wchar_t wide[MaximumChatBytes + 1];
        entry_->GetText(wide, static_cast<int>(std::size(wide)));
        if (wide[0]) {
            RememberSent(wide);
            char text[MaximumChatBytes * MaximumUtf8BytesPerCharacter + 1];
            vgui2::localize()->ConvertUnicodeToANSI(wide, text, sizeof(text));
            int length = static_cast<int>(std::strlen(text));
            if (length > MaximumChatBytes) {
                // Cut at a whole UTF-8 character.
                length = MaximumChatBytes;
                while (length > 0 && (static_cast<unsigned char>(text[length]) & Utf8ContinuationMask) ==
                    Utf8ContinuationBits) {
                    --length;
                }
                text[length] = 0;
            }
            for (char* scan = text; *scan; ++scan) {
                // ';' would end the command, as in the engine prompt; a pasted line break would start another.
                if (*scan == ';') {
                    *scan = ',';
                } else if (static_cast<unsigned char>(*scan) < FirstPrintableCharacter) {
                    *scan = ' ';
                }
            }
            char command[MessageTypeBytes + sizeof(text) + sizeof(" \"\"")];
            std::snprintf(command, sizeof(command), "%s \"%s\"", messageType_, text);
            gEngfuncs.pfnClientCmd(command);
        }
        Close(false);
    }

    // Up is older (direction 1), Down newer (-1); Up stops at the oldest, and Down past the newest brings back the
    // unsent text.
    void Recall(int direction) {
        if (sentLines.empty()) {
            return;
        }
        const int count = static_cast<int>(sentLines.size());
        if (recall_ < 0) {
            if (direction < 0) {
                return;
            }
            wchar_t current[MaximumChatBytes + 1];
            entry_->GetText(current, static_cast<int>(std::size(current)));
            draft_ = current;
            recall_ = count - 1;
        } else {
            recall_ -= direction;
            if (recall_ >= count) {
                recall_ = -1;
                entry_->SetText(draft_.c_str());
                entry_->GotoTextEnd();
                return;
            }
            if (recall_ < 0) {
                recall_ = 0;
            }
        }
        entry_->SetText(sentLines[recall_].c_str());
        entry_->GotoTextEnd();
    }

    // The character typed by the key that opened the window must not end up in the entry. Its text can also reach
    // the panel that had the keyboard before, so only the first character counts, and only until a key press of its
    // own reaches the window: the text that follows such a press was typed in the window.
    bool SwallowOpeningCharacter() {
        constexpr int FirstTextKey = ' ';
        constexpr int LastTextKey = '~';
        if (swallowedOpeningCharacter_) {
            return false;
        }
        swallowedOpeningCharacter_ = true;
        if (openKey_ < FirstTextKey || openKey_ > LastTextKey) {
            return false;
        }
        return gEngfuncs.GetAbsoluteTime() - openTime_ <= OpeningCharacterWindowSeconds;
    }

    void NoteKeyPressed() {
        swallowedOpeningCharacter_ = true;
    }

    void FocusEntry() {
        entry_->RequestFocus(0);
    }

    ChatEntry* Entry() {
        return entry_;
    }

    void AppendLine(const ChatLine& line, bool lineBreakBefore) {
        if (lineBreakBefore) {
            history_->InsertChar(L'\n');
        }
        for (const ChatSegment& segment : line.segments) {
            history_->InsertColorChange(segment.color);
            history_->InsertString(line.text.substr(segment.start, segment.length).c_str());
        }
    }

    void AddLine(const ChatLine& line) {
        if (!IsVisible()) {
            // Rebuilt from the history when the window opens.
            return;
        }
        // Follow new lines only while the reader is at the end; RichText keeps an earlier position as it is.
        const bool follow = scrollToEnd_ > 0 || HistoryAtEnd();
        AppendLine(line, history.size() > 1);
        if (follow) {
            scrollToEnd_ = ScrollToEndPasses;
        }
    }

    bool HistoryAtEnd() {
        auto* scrollBar = dynamic_cast<vgui2::ScrollBar*>(history_->FindChildByName("ScrollBar", false));
        if (!scrollBar || !scrollBar->IsVisible()) {
            return true;
        }
        int minimum = 0;
        int maximum = 0;
        scrollBar->GetRange(minimum, maximum);
        return minimum + scrollBar->GetValue() + scrollBar->GetRangeWindow() >= maximum;
    }

    void Rebuild() {
        history_->SetText(L"");
        bool first = true;
        for (const ChatLine& line : history) {
            AppendLine(line, !first);
            first = false;
        }
        scrollToEnd_ = ScrollToEndPasses;
    }

    void OnThink() override {
        BaseClass::OnThink();
        if (!IsVisible()) {
            return;
        }
        // Keep the keyboard here while open: a click elsewhere would hand it back to the game keys.
        const vgui2::VPANEL focus = vgui2::input()->GetFocus();
        if (!focus || (focus != GetVPanel() && !vgui2::ipanel()->HasParent(focus, GetVPanel()))) {
            entry_->RequestFocus(0);
        }
        if (scrollToEnd_ > 0) {
            history_->GotoTextEnd();
            --scrollToEnd_;
        }
        int screenWide = 0;
        int screenTall = 0;
        vgui2::surface()->GetScreenSize(screenWide, screenTall);
        if (screenWide != laidOutWidth_ || screenTall != laidOutHeight_ || gHUD.m_iHudScale != laidOutHudScale_) {
            LayoutForScreen();
        }
    }

    void OnKeyCodeTyped(vgui2::KeyCode code) override {
        // Keys a child passes up, or keys typed while the window's empty area has the focus. Never hand them back
        // to the entry, which would pass them up again; nor on to the game's panels.
        if (code == vgui2::KEY_ESCAPE) {
            Close(true);
        } else if (code == vgui2::KEY_ENTER || code == vgui2::KEY_PAD_ENTER) {
            Send();
        }
    }

protected:
    // The window covers the whole screen, transparently, so the mouse pointer stays visible everywhere while typing.
    // Only the chat box is drawn.
    void PaintBackground() override {
        int entryX = 0;
        int entryY = 0;
        int entryWidth = 0;
        int entryHeight = 0;
        entry_->GetBounds(entryX, entryY, entryWidth, entryHeight);
        const int fieldX = entryX - padding_ / 2;
        const int fieldWidth = entryWidth + padding_ / 2;
        if (cse::ui::ControlsSmokedGlass()) {
            vgui2::smoked::Surface(this, {boxX_, boxY_, boxWidth_, boxHeight_});
            const float radius = static_cast<float>(vgui2::smoked::Pixels(cse::ui::ControlRadius));
            vgui2::smoked::Fill(fieldX, entryY, fieldWidth, entryHeight, radius,
                vgui2::smoked::ColorOf(cse::ui::Field));
            vgui2::smoked::Outline(fieldWidth, entryHeight, radius, vgui2::smoked::ColorOf(cse::ui::Accent),
                fieldX, entryY);
            return;
        }
        vgui2::surface()->DrawSetColor(WindowFill);
        vgui2::surface()->DrawFilledRect(boxX_, boxY_, boxX_ + boxWidth_, boxY_ + boxHeight_);
        vgui2::surface()->DrawSetColor(WindowEdge);
        vgui2::surface()->DrawOutlinedRect(boxX_, boxY_, boxX_ + boxWidth_, boxY_ + boxHeight_);
        vgui2::surface()->DrawSetColor(EntryFill);
        vgui2::surface()->DrawFilledRect(fieldX, entryY, fieldX + fieldWidth, entryY + entryHeight);
        vgui2::surface()->DrawSetColor(EntryEdge);
        vgui2::surface()->DrawOutlinedRect(fieldX, entryY, fieldX + fieldWidth, entryY + entryHeight);
    }

    void Paint() override {
        if (!font_) {
            return;
        }
        int entryX = 0;
        int entryY = 0;
        int entryWidth = 0;
        int entryHeight = 0;
        entry_->GetBounds(entryX, entryY, entryWidth, entryHeight);
        const int textTall = vgui2::surface()->GetFontTall(font_);
        vgui2::surface()->DrawSetTextFont(font_);
        vgui2::surface()->DrawSetTextColor(ChatTextColor());
        vgui2::surface()->DrawSetTextPos(boxX_ + padding_, entryY + (entryHeight - textTall) / 2);
        vgui2::surface()->DrawPrintText(prompt_, static_cast<int>(std::wcslen(prompt_)));
    }

private:
    void SetPrompt() {
        const char* token = nullptr;
        const wchar_t* fallback = nullptr;
        if (!std::strcmp(messageType_, "say")) {
            token = "#CSE_Chat_Say";
            fallback = L"Say:";
        } else if (!std::strcmp(messageType_, "say_team")) {
            token = "#CSE_Chat_SayTeam";
            fallback = L"Say (team):";
        }
        const wchar_t* localized = token ? vgui2::localize()->Find(token) : nullptr;
        if (localized || fallback) {
            std::swprintf(prompt_, PromptCharacters, L"%ls", localized ? localized : fallback);
            return;
        }
        wchar_t command[MessageTypeBytes];
        vgui2::localize()->ConvertANSIToUnicode(messageType_, command, sizeof(command));
        std::swprintf(prompt_, PromptCharacters, L"%ls:", command);
    }

    void RememberSent(const wchar_t* text) {
        if (!sentLines.empty() && sentLines.back() == text) {
            return;
        }
        sentLines.push_back(text);
        if (static_cast<int>(sentLines.size()) > MaximumSentLines) {
            sentLines.erase(sentLines.begin());
        }
    }

    // Bottom left over the HUD chat lines, ending just above the HUD numbers. The panel is laid out in screen
    // pixels; the HUD numbers are drawn on the HUD canvas, gHUD.m_iHudScale pixels per unit.
    void LayoutForScreen() {
        int screenWide = 0;
        int screenTall = 0;
        vgui2::surface()->GetScreenSize(screenWide, screenTall);
        font_ = ChatFont();
        if (font_) {
            history_->SetFont(font_);
            entry_->SetFont(font_);
        }
        const int textTall = font_ ? vgui2::surface()->GetFontTall(font_) : FallbackFontTall;
        padding_ = textTall / PaddingFontDivisor > MinimumPadding ? textTall / PaddingFontDivisor : MinimumPadding;
        int width = static_cast<int>(screenWide * WindowWidthFraction);
        width = width < MinimumWindowWidth ? MinimumWindowWidth : width;
        width = width > screenWide - ScreenMargin * 2 ? screenWide - ScreenMargin * 2 : width;
        const int historyHeight = textTall * VisibleHistoryLines + padding_;
        const int entryHeight = textTall + padding_;
        const int height = padding_ + historyHeight + padding_ + entryHeight + padding_;
        int bottom = 0;
        if ((g_iUser1 || gEngfuncs.IsSpectateOnly()) && gViewPortInterface) {
            bottom = screenTall - gViewPortInterface->GetSpectatorBottomBarHeight() - SpectatorBarGap;
        } else {
            bottom = screenTall - static_cast<int>(gHUD.m_iFontHeight * HudChatBottomInFontHeights) * gHUD.m_iHudScale;
        }
        const int top = bottom - height;
        SetBounds(0, 0, screenWide, screenTall);
        boxX_ = ScreenMargin;
        boxY_ = top < 0 ? 0 : top;
        boxWidth_ = width;
        boxHeight_ = height;
        history_->SetBounds(boxX_ + padding_, boxY_ + padding_, width - padding_ * 2, historyHeight);
        history_->ApplyScrollBarWidth();
        int promptWidth = 0;
        int promptHeight = 0;
        if (font_) {
            vgui2::surface()->GetTextSize(font_, prompt_, promptWidth, promptHeight);
        }
        const int entryOffset = padding_ + promptWidth + padding_;
        entry_->SetBounds(boxX_ + entryOffset, boxY_ + padding_ + historyHeight + padding_,
            width - entryOffset - padding_, entryHeight);
        laidOutWidth_ = screenWide;
        laidOutHeight_ = screenTall;
        laidOutHudScale_ = gHUD.m_iHudScale;
    }

    ChatHistory* history_ = nullptr;
    ChatEntry* entry_ = nullptr;
    vgui2::HFont font_ = 0;
    int padding_ = MinimumPadding;
    int laidOutWidth_ = 0;
    int laidOutHeight_ = 0;
    int laidOutHudScale_ = 0;
    int boxX_ = 0;
    int boxY_ = 0;
    int boxWidth_ = 0;
    int boxHeight_ = 0;
    char messageType_[MessageTypeBytes] = "say";
    wchar_t prompt_[PromptCharacters] = L"Say:";
    int openKey_ = 0;
    double openTime_ = 0.0;
    bool swallowedOpeningCharacter_ = false;
    int recall_ = -1;
    std::wstring draft_;
    int scrollToEnd_ = 0;
};

ChatWindow* chatWindow = nullptr;

void ChatHistory::ApplySchemeSettings(vgui2::IScheme* scheme) {
    BaseClass::ApplySchemeSettings(scheme);
    if (const vgui2::HFont font = ChatFont()) {
        SetFont(font);
    }
    SetFgColor(ChatTextColor());
    SetBgColor(Clear);
    SetBorder(nullptr);
    SetPaintBorderEnabled(false);
    ApplyScrollBarWidth();
}

void ChatHistory::OnKeyCodeTyped(vgui2::KeyCode code) {
    if (ShortcutModifierDown() && (code == vgui2::KEY_C || code == vgui2::KEY_INSERT)) {
        CopySelected();
        return;
    }
    if (ShortcutModifierDown() && code == vgui2::KEY_A) {
        SelectAllText();
        return;
    }
    if (code == vgui2::KEY_ESCAPE) {
        window_->Close(true);
        return;
    }
    // Typing after selecting history text goes on in the entry.
    window_->FocusEntry();
    window_->Entry()->OnKeyCodeTyped(code);
}

void ChatHistory::OnKeyTyped(wchar_t character) {
    window_->FocusEntry();
    window_->Entry()->OnKeyTyped(character);
}

void ChatEntry::OnKeyCodeTyped(vgui2::KeyCode code) {
#if defined(__APPLE__)
    // The stock entry knows only Control shortcuts; macOS players reach for Command.
    const bool command = vgui2::input()->IsKeyDown(vgui2::KEY_LWIN) || vgui2::input()->IsKeyDown(vgui2::KEY_RWIN);
    if (command) {
        switch (code) {
        case vgui2::KEY_A:
            SelectAllText(false);
            return;
        case vgui2::KEY_C:
            CopySelected();
            return;
        case vgui2::KEY_V:
            DeleteSelected();
            Paste();
            return;
        case vgui2::KEY_X:
            CutSelected();
            return;
        case vgui2::KEY_Z:
            Undo();
            return;
        default:
            break;
        }
    }
#endif
    switch (code) {
    case vgui2::KEY_ENTER:
    case vgui2::KEY_PAD_ENTER:
        window_->Send();
        return;
    case vgui2::KEY_ESCAPE:
        window_->Close(true);
        return;
    case vgui2::KEY_UP:
        window_->Recall(1);
        return;
    case vgui2::KEY_DOWN:
        window_->Recall(-1);
        return;
    case vgui2::KEY_TAB:
        // No focus hopping.
        return;
    default:
        BaseClass::OnKeyCodeTyped(code);
        return;
    }
}

// Typing and pasting stop at the engine prompt's byte limit, so everything shown is sent.
void ChatEntry::InsertChar(wchar_t character) {
    if (static_cast<unsigned long>(character) >= FirstPrintableCharacter) {
        wchar_t text[MaximumChatBytes + 1];
        GetText(text, static_cast<int>(std::size(text)));
        int bytes = Utf8Bytes(character);
        for (const wchar_t* scan = text; *scan; ++scan) {
            bytes += Utf8Bytes(*scan);
        }
        if (bytes > MaximumChatBytes) {
            vgui2::surface()->PlaySound("Resource\\warning.wav");
            return;
        }
    }
    BaseClass::InsertChar(character);
}

void ChatEntry::OnKeyCodePressed(vgui2::KeyCode code) {
    window_->NoteKeyPressed();
    BaseClass::OnKeyCodePressed(code);
}

void ChatEntry::OnKeyTyped(wchar_t character) {
    if (window_->SwallowOpeningCharacter()) {
        return;
    }
    BaseClass::OnKeyTyped(character);
}

} // namespace

void ChatWindow_Init() {
    hudChatWindow = gEngfuncs.pfnRegisterVariable(const_cast<char*>("hud_chat_window"), const_cast<char*>("1"),
        FCVAR_ARCHIVE);
}

// Open means really on screen; a window that is not drawn must not hide the HUD chat lines.
bool ChatWindow_IsOpen() {
    return chatWindow && chatWindow->IsVisible() && PanelFullyVisible(chatWindow->GetVPanel());
}

void ChatWindow_Close() {
    if (chatWindow) {
        chatWindow->Close(false);
    }
}

bool ChatWindow_KeyEvent(int down, int keynum, const char* binding) {
    if (!down || ChatWindow_IsOpen() || !hudChatWindow || hudChatWindow->value == 0.0f || !gViewPortInterface ||
        !ChatParentPanel()) {
        return false;
    }
    char command[MessageTypeBytes];
    char argument[MessageTypeBytes];
    if (!ParseBinding(binding, command, sizeof(command), argument, sizeof(argument))) {
        return false;
    }
    const char* messageType = nullptr;
    if (!stricmp(command, "messagemode")) {
        // As in the engine, "messagemode <command>" sends <command>.
        messageType = argument[0] ? argument : "say";
    } else if (!stricmp(command, "messagemode2")) {
        messageType = "say_team";
    } else {
        return false;
    }
    if (!chatWindow) {
        chatWindow = new ChatWindow();
        chatWindow->SetParent(ChatParentPanel());
        chatWindow->MakePopup(false, false);
    }
    chatWindow->Open(messageType, keynum);
    if (!ChatWindow_IsOpen()) {
        // It could not be shown: the engine prompt opens instead.
        chatWindow->Close(false);
        return false;
    }
    return true;
}

bool ChatWindow_ConsumeKeyPress(int key) {
    if (key != K_ESCAPE) {
        return false;
    }
    if (ChatWindow_IsOpen()) {
        chatWindow->Close(false);
        return true;
    }
    // The entry saw this Escape first and closed the window already.
    if (escapeCloseTime >= 0.0 && gEngfuncs.GetAbsoluteTime() - escapeCloseTime <= EscapeEchoSeconds) {
        escapeCloseTime = -1.0;
        return true;
    }
    return false;
}

void ChatWindow_Frame() {
    if (!chatWindow || !chatWindow->IsVisible()) {
        return;
    }
    // The main menu or console came up while typing, or a panel above the window was hidden: close it, so it keeps
    // neither the mouse pointer nor the keyboard while nobody can see it.
    if (GameMenuVisible() || !PanelFullyVisible(chatWindow->GetVPanel())) {
        chatWindow->Close(false);
    }
}

void ChatWindow_BeginLine() {
    building.text.clear();
    building.segments.clear();
    buildingLine = true;
}

void ChatWindow_AddText(const wchar_t* text, int length, const float* color) {
    if (!buildingLine || !text) {
        return;
    }
    ChatSegment segment{};
    segment.start = static_cast<int>(building.text.size());
    segment.color = color ? Color(static_cast<int>(color[0] * MaximumColorComponent),
        static_cast<int>(color[1] * MaximumColorComponent), static_cast<int>(color[2] * MaximumColorComponent),
        MaximumColorComponent) : ChatTextColor();
    for (int index = 0; index < length && text[index]; ++index) {
        // The HUD chat draws no color codes or other control characters either.
        if (text[index] >= FirstPrintableCharacter) {
            building.text.push_back(text[index]);
        }
    }
    segment.length = static_cast<int>(building.text.size()) - segment.start;
    if (segment.length > 0) {
        building.segments.push_back(segment);
    }
}

void ChatWindow_EndLine() {
    if (!buildingLine) {
        return;
    }
    buildingLine = false;
    if (building.text.empty()) {
        return;
    }
    history.push_back(building);
    while (static_cast<int>(history.size()) > ChatWindowHistoryLines) {
        history.pop_front();
    }
    if (chatWindow) {
        chatWindow->AddLine(history.back());
    }
}

void ChatWindow_ClearHistory() {
    history.clear();
    if (chatWindow && chatWindow->IsVisible()) {
        chatWindow->Rebuild();
    }
}

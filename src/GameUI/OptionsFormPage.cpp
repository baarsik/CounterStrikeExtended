#include "OptionsFormPage.h"

#include "Button.h"
#include "ComboBox.h"
#include "ImagePanel.h"
#include "Label.h"
#include "Menu.h"
#include "ScrollBar.h"
#include "TextImage.h"
#include "../vgui2/controls/SmokedGlass.h"
#include "vgui/IInput.h"
#include "vgui/ILocalize.h"
#include "vgui/IPanel.h"
#include "vgui/KeyValues.h"
#include "vgui_controls/Controls.h"

#include <algorithm>
#include <string>

namespace {

// Original metrics, in resource units at the 640x480 reference, matching the Interface page's classic grid.
constexpr int OriginalInset = 16;
constexpr int OriginalGap = 8;
constexpr int OriginalRowHeight = 24;
constexpr int OriginalSectionHeight = 20;
constexpr int OriginalSectionGap = 8;
constexpr int OriginalTrailingWidth = 56;
constexpr int OriginalScrollbarWidth = 16;
constexpr int OriginalNoteHeight = 18;

// Smoked metrics, in Smoked pixels at the 1080-line reference.
constexpr int SmokedInset = 12;
constexpr int SmokedSectionHeight = 28;
constexpr int SmokedSectionGap = 16;
constexpr int SmokedTrailingWidth = 64;
constexpr int SmokedNoteHeight = 20;

// The label column takes the widest caption, but never less than a third or more than two fifths of the page.
constexpr int LabelColumnMinimumDivisor = 3;
constexpr int LabelColumnMaximumNumerator = 2;
constexpr int LabelColumnMaximumDenominator = 5;

// Sizes a wrapped label to its text at this width and returns the height.
int MeasureWrapped(vgui2::Label* label, int width, int minimumHeight) {
    label->SetSize(width, minimumHeight);
    label->GetTextImage()->SetSize(width, minimumHeight);
    int contentWidth = 0;
    int contentHeight = 0;
    // GetContentSize initializes the label font; then measure the wrapped text rather than the old image height.
    label->GetContentSize(contentWidth, contentHeight);
    label->GetTextImage()->GetContentSize(contentWidth, contentHeight);
    const int height = (std::max)(minimumHeight, contentHeight);
    label->SetTall(height);
    return height;
}

// Label applies its font and wrapping through resource settings rather than public setters.
class FormLabel : public vgui2::Label {
public:
    FormLabel(vgui2::Panel* parent, const char* name, const char* text, const char* font, bool wrap)
        : vgui2::Label(parent, name, text) {
        KeyValues* settings = new KeyValues("FormLabel");
        if (font) {
            settings->SetString("font", font);
        }
        if (wrap) {
            settings->SetInt("wrap", 1);
        }
        ApplySettings(settings);
        settings->deleteThis();
        SetContentAlignment(wrap ? vgui2::Label::a_northwest : vgui2::Label::a_west);
        SetTextInset(0, 0);
        SetTabPosition(0);
    }
};

vgui2::Label* CreateFormLabel(vgui2::Panel* parent, const char* name, const char* text, const char* font, bool wrap) {
    return new FormLabel(parent, name, text, font, wrap);
}

} // namespace

COptionsFormPage::COptionsFormPage(vgui2::Panel* parent, const char* name)
    : vgui2::PropertyPage(parent, name, true) {
    m_scrollBar = new vgui2::ScrollBar(this, "FormScrollBar", true);
    m_scrollBar->SetVisible(false);
    m_scrollBar->AddActionSignalTarget(this);
    m_scrollBar->SetTabPosition(0);
}

vgui2::Label* COptionsFormPage::AddSection(const char* name, const char* text) {
    vgui2::Label* heading = CreateFormLabel(this, name, text, "DefaultSmall", false);
    heading->SetTextColorState(vgui2::Label::CS_DULL);
    m_rows.push_back({RowKind::Section, heading, nullptr, nullptr, true, 0, 0});
    return heading;
}

namespace {

// Text and pictures, such as value readouts and the microphone meter, are not tab stops; buttons are labels too.
bool TakesFocus(vgui2::Panel* control) {
    const bool text = dynamic_cast<vgui2::Label*>(control) && !dynamic_cast<vgui2::Button*>(control);
    return !text && !dynamic_cast<vgui2::ImagePanel*>(control);
}

} // namespace

vgui2::Label* COptionsFormPage::AddRow(const char* labelText, vgui2::Panel* field, vgui2::Panel* trailing) {
    vgui2::Label* label = nullptr;
    if (labelText) {
        const std::string name = std::string(field->GetName()) + "Label";
        label = CreateFormLabel(this, name.c_str(), labelText, nullptr, false);
        label->SetAssociatedControl(field);
    }
    for (vgui2::Panel* control : {field, trailing}) {
        if (control) {
            control->SetTabPosition(TakesFocus(control) ? m_nextTabPosition++ : 0);
        }
    }
    m_rows.push_back({RowKind::Field, label, field, trailing, true, 0, 0});
    return label;
}

vgui2::Label* COptionsFormPage::AddNote(const char* name, const char* text) {
    vgui2::Label* note = CreateFormLabel(this, name, text, "DefaultSmall", true);
    note->SetTextColorState(vgui2::Label::CS_DULL);
    m_rows.push_back({RowKind::Note, note, nullptr, nullptr, true, 0, 0});
    return note;
}

vgui2::Label* COptionsFormPage::AddSectionNote(const char* name, const char* text) {
    vgui2::Label* note = AddNote(name, text);
    m_rows.back().kind = RowKind::SectionNote;
    return note;
}

vgui2::Label* COptionsFormPage::AddNotice(const char* name, const char* text) {
    vgui2::Label* notice = CreateFormLabel(this, name, text, nullptr, true);
    notice->SetTextColorState(vgui2::Label::CS_BRIGHT);
    m_rows.push_back({RowKind::Notice, notice, nullptr, nullptr, true, 0, 0});
    return notice;
}

vgui2::Label* COptionsFormPage::CreateValueLabel(const char* name) {
    auto* value = new vgui2::Label(this, name, "");
    value->SetContentAlignment(vgui2::Label::a_east);
    value->SetTabPosition(0);
    return value;
}

namespace {

constexpr char ChoiceValueKey[] = "value";

template <typename Text>
void AddValuedItem(vgui2::ComboBox* combo, const Text* text, int value) {
    KeyValues* data = new KeyValues("Choice", ChoiceValueKey, value);
    combo->AddItem(text, data);
    data->deleteThis();
}

} // namespace

void COptionsFormPage::AddChoice(vgui2::ComboBox* combo, const char* text, int value) {
    AddValuedItem(combo, text, value);
}

void COptionsFormPage::AddChoice(vgui2::ComboBox* combo, const wchar_t* text, int value) {
    AddValuedItem(combo, text, value);
}

int COptionsFormPage::ChoiceValue(vgui2::ComboBox* combo, int fallback) {
    KeyValues* data = combo->GetActiveItemUserData();
    return data ? data->GetInt(ChoiceValueKey, fallback) : fallback;
}

bool COptionsFormPage::SelectChoice(vgui2::ComboBox* combo, int value) {
    vgui2::Menu* menu = combo->GetMenu();
    for (int row = 0; row < menu->GetItemCount(); ++row) {
        KeyValues* data = combo->GetItemUserData(menu->GetMenuID(row));
        if (data && data->FindKey(ChoiceValueKey) && data->GetInt(ChoiceValueKey) == value) {
            combo->ActivateItemByRow(row);
            return true;
        }
    }
    return false;
}

std::wstring COptionsFormPage::FormatText(const char* token, const wchar_t* first, const wchar_t* second) {
    wchar_t* format = vgui2::localize()->Find(token);
    if (!format) {
        return second ? std::wstring(first) + L" " + second : std::wstring(first);
    }
    // Room for a device name and its details; ConstructString truncates anything longer.
    constexpr int FormattedCharacters = 256;
    wchar_t text[FormattedCharacters]{};
    const int argumentCount = second ? 2 : 1;
    vgui2::localize()->ConstructString(text, sizeof(text), format, argumentCount, first, second);
    return text;
}

std::wstring COptionsFormPage::WideText(const char* text) {
    // The longest UTF-8 name the system reports for a display or an audio device fits comfortably.
    constexpr int WideCharacters = 256;
    wchar_t wide[WideCharacters]{};
    vgui2::localize()->ConvertANSIToUnicode(text ? text : "", wide, sizeof(wide));
    return wide;
}

COptionsFormPage::Row* COptionsFormPage::RowOf(vgui2::Panel* member) {
    for (Row& row : m_rows) {
        if (row.label == member || row.field == member || row.trailing == member) {
            return &row;
        }
    }
    return nullptr;
}

const COptionsFormPage::Row* COptionsFormPage::RowOf(vgui2::Panel* member) const {
    return const_cast<COptionsFormPage*>(this)->RowOf(member);
}

void COptionsFormPage::SetRowShown(vgui2::Panel* member, bool shown) {
    Row* row = RowOf(member);
    if (!row || row->shown == shown) {
        return;
    }
    row->shown = shown;
    for (vgui2::Panel* panel : {static_cast<vgui2::Panel*>(row->label), row->field, row->trailing}) {
        if (panel) {
            panel->SetVisible(shown);
        }
    }
    InvalidateLayout(false, false);
}

bool COptionsFormPage::IsRowShown(vgui2::Panel* member) const {
    const Row* row = RowOf(member);
    return row && row->shown;
}

COptionsFormPage::Metrics COptionsFormPage::CurrentMetrics() const {
    auto* self = const_cast<COptionsFormPage*>(this);
    if (cse::ui::ControlsSmokedGlass()) {
        using vgui2::smoked::Pixels;
        return {Pixels(SmokedInset), Pixels(cse::ui::ContentGap), Pixels(cse::ui::ControlHeight),
            Pixels(SmokedSectionHeight), Pixels(SmokedSectionGap), Pixels(SmokedTrailingWidth),
            Pixels(cse::ui::ScrollbarWidth), Pixels(SmokedNoteHeight)};
    }
    return {self->GetProportionalScaledValue(OriginalInset), self->GetProportionalScaledValue(OriginalGap),
        self->GetProportionalScaledValue(OriginalRowHeight), self->GetProportionalScaledValue(OriginalSectionHeight),
        self->GetProportionalScaledValue(OriginalSectionGap), self->GetProportionalScaledValue(OriginalTrailingWidth),
        self->GetProportionalScaledValue(OriginalScrollbarWidth),
        self->GetProportionalScaledValue(OriginalNoteHeight)};
}

int COptionsFormPage::LabelColumnWidth(int width, const Metrics& metrics) const {
    int widest = 0;
    for (const Row& row : m_rows) {
        if (row.kind != RowKind::Field || !row.shown || !row.label) {
            continue;
        }
        int contentWidth = 0;
        int contentHeight = 0;
        row.label->GetContentSize(contentWidth, contentHeight);
        widest = (std::max)(widest, contentWidth);
    }
    const int minimum = width / LabelColumnMinimumDivisor;
    const int maximum = width * LabelColumnMaximumNumerator / LabelColumnMaximumDenominator;
    return (std::min)(maximum, (std::max)(minimum, widest + metrics.gap));
}

int COptionsFormPage::Arrange(int width, int offset, const Metrics& metrics) {
    const int labelWidth = LabelColumnWidth(width, metrics);
    const int fieldX = metrics.inset + labelWidth + metrics.gap;
    const int fieldWidth = (std::max)(0, width - labelWidth - metrics.gap);
    int top = metrics.inset;
    bool first = true;
    RowKind previous = RowKind::Section;
    for (Row& row : m_rows) {
        if (!row.shown) {
            continue;
        }
        switch (row.kind) {
        case RowKind::Section: {
            if (!first) {
                top += metrics.sectionGap;
            }
            row.top = top;
            row.height = metrics.sectionHeight;
            row.label->SetBounds(metrics.inset, top - offset, width, metrics.sectionHeight);
            break;
        }
        case RowKind::Field: {
            row.top = top;
            row.height = metrics.rowHeight;
            if (row.label) {
                row.label->SetBounds(metrics.inset, top - offset, labelWidth, metrics.rowHeight);
            }
            int controlWidth = fieldWidth;
            if (row.trailing) {
                controlWidth = (std::max)(0, fieldWidth - metrics.trailingWidth - metrics.gap);
                row.trailing->SetBounds(fieldX + controlWidth + metrics.gap, top - offset, metrics.trailingWidth,
                    metrics.rowHeight);
            }
            row.field->SetBounds(fieldX, top - offset, controlWidth, metrics.rowHeight);
            break;
        }
        case RowKind::Notice: {
            row.top = top;
            row.height = MeasureWrapped(row.label, width, metrics.minimumNoteHeight);
            row.label->SetPos(metrics.inset, top - offset);
            break;
        }
        case RowKind::SectionNote: {
            // Clear of the heading's rule, as a note under a heading is.
            top += metrics.gap / 2;
            row.top = top;
            row.height = MeasureWrapped(row.label, width, metrics.minimumNoteHeight);
            row.label->SetPos(metrics.inset, top - offset);
            break;
        }
        case RowKind::Note: {
            // A note belongs to the row above it, so it sits closer to it than rows sit to each other. Under a
            // heading it stands in for the row, so it keeps clear of the heading's rule instead.
            top += previous == RowKind::Section ? metrics.gap / 2 : -metrics.gap / 2;
            row.top = top;
            row.height = MeasureWrapped(row.label, fieldWidth, metrics.minimumNoteHeight);
            row.label->SetPos(fieldX, top - offset);
            break;
        }
        }
        top += row.height + (row.kind == RowKind::Section ? 0 : metrics.gap);
        previous = row.kind;
        first = false;
    }
    return top - metrics.gap + metrics.inset;
}

void COptionsFormPage::PerformLayout() {
    BaseClass::PerformLayout();
    const Metrics metrics = CurrentMetrics();
    const int pageHeight = GetTall();
    int width = (std::max)(0, GetWide() - metrics.inset * 2);
    m_contentHeight = Arrange(width, 0, metrics);
    const bool scrolls = m_contentHeight > pageHeight;
    if (scrolls) {
        width = (std::max)(0, width - metrics.scrollbarWidth);
        m_contentHeight = Arrange(width, 0, metrics);
    }
    m_offset = scrolls ? (std::clamp)(m_offset, 0, m_contentHeight - pageHeight) : 0;
    Arrange(width, m_offset, metrics);

    m_scrollBar->SetVisible(scrolls);
    if (scrolls) {
        m_scrollBar->SetBounds(GetWide() - metrics.scrollbarWidth, 0, metrics.scrollbarWidth, pageHeight);
        m_scrollBar->SetRange(0, m_contentHeight);
        m_scrollBar->SetRangeWindow(pageHeight);
        m_scrollBar->SetButtonPressedScrollValue(metrics.rowHeight + metrics.gap);
        m_scrollBar->SetValue(m_offset);
    }

    if (cse::ui::ControlsSmokedGlass()) {
        // Headings and notes are secondary text in Smoked; Original colours them through their text state.
        const Color secondary = vgui2::smoked::ColorOf(cse::ui::SecondaryText);
        const Color accent = vgui2::smoked::ColorOf(cse::ui::Accent);
        for (const Row& row : m_rows) {
            if (row.kind == RowKind::Notice) {
                row.label->SetFgColor(accent);
            } else if (row.kind != RowKind::Field) {
                row.label->SetFgColor(secondary);
            }
        }
    }
}

// Smoked draws a hairline under each section heading, like a grouped settings list.
void COptionsFormPage::Paint() {
    BaseClass::Paint();
    if (!cse::ui::ControlsSmokedGlass()) {
        return;
    }
    const Color edge = vgui2::smoked::ColorOf(cse::ui::Edge);
    constexpr int HairlineHeight = 1;
    for (const Row& row : m_rows) {
        if (row.kind != RowKind::Section || !row.shown) {
            continue;
        }
        int x = 0;
        int y = 0;
        int wide = 0;
        int tall = 0;
        row.label->GetBounds(x, y, wide, tall);
        vgui2::surface()->DrawSetColor(edge);
        vgui2::surface()->DrawFilledRect(x, y + tall - HairlineHeight, x + wide, y + tall);
    }
}

void COptionsFormPage::ScrollTo(int offset) {
    const int limit = (std::max)(0, m_contentHeight - GetTall());
    const int clamped = (std::clamp)(offset, 0, limit);
    if (clamped == m_offset) {
        return;
    }
    m_offset = clamped;
    InvalidateLayout(true, false);
}

void COptionsFormPage::OnMouseWheeled(int delta) {
    if (!m_scrollBar->IsVisible()) {
        BaseClass::OnMouseWheeled(delta);
        return;
    }
    const Metrics metrics = CurrentMetrics();
    ScrollTo(m_offset - delta * (metrics.rowHeight + metrics.gap));
}

void COptionsFormPage::OnScrollBarMoved(int position) {
    ScrollTo(position);
}

const COptionsFormPage::Row* COptionsFormPage::RowHolding(vgui2::VPANEL panel) const {
    for (const Row& row : m_rows) {
        for (vgui2::Panel* member : {row.field, row.trailing}) {
            if (member && (member->GetVPanel() == panel || vgui2::ipanel()->HasParent(panel, member->GetVPanel()))) {
                return &row;
            }
        }
    }
    return nullptr;
}

// Tabbing onto a control that is scrolled out of view brings it into view.
void COptionsFormPage::OnThink() {
    BaseClass::OnThink();
    const vgui2::VPANEL focus = vgui2::input()->GetFocus();
    if (focus == m_lastFocus) {
        return;
    }
    m_lastFocus = focus;
    const Row* row = focus && m_scrollBar->IsVisible() ? RowHolding(focus) : nullptr;
    if (!row || !row->shown) {
        return;
    }
    const Metrics metrics = CurrentMetrics();
    if (row->top - metrics.inset < m_offset) {
        ScrollTo(row->top - metrics.inset);
    } else if (row->top + row->height + metrics.inset > m_offset + GetTall()) {
        ScrollTo(row->top + row->height + metrics.inset - GetTall());
    }
}

void COptionsFormPage::OnPageShow() {
    BaseClass::OnPageShow();
    InvalidateLayout(false, false);
}

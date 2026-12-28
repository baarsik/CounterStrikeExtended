#pragma once

#include "PropertyPage.h"

#include <string>
#include <vector>

namespace vgui2 {
class ComboBox;
class Label;
class ScrollBar;
}

// An Options page built in code: one column of rows under section headings, laid out the same way in both VGUI
// styles. Each row is a label and a field, optionally followed by a value or a second control, and a field can
// carry a wrapped note under it. The page scrolls with the mouse wheel and a scroll bar when its rows are taller
// than the page, and keeps the focused control in view while tabbing.
class COptionsFormPage : public vgui2::PropertyPage {
    DECLARE_CLASS_SIMPLE_NAMED(COptionsFormPage, vgui2::PropertyPage, "PropertyPage");

public:
    COptionsFormPage(vgui2::Panel* parent, const char* name);

    // Combo box items that carry a value, so a page reads and selects choices by value rather than by row.
    static void AddChoice(vgui2::ComboBox* combo, const char* text, int value);
    static void AddChoice(vgui2::ComboBox* combo, const wchar_t* text, int value);
    static int ChoiceValue(vgui2::ComboBox* combo, int fallback);
    // Selects the item with this value and returns whether there was one.
    static bool SelectChoice(vgui2::ComboBox* combo, int value);

    // The localized format token filled with up to two arguments ("%s1", "%s2"). A missing token shows the
    // arguments alone, separated by a space.
    static std::wstring FormatText(const char* token, const wchar_t* first, const wchar_t* second = nullptr);
    // UTF-8 text, such as a device name reported by the system, as a wide string.
    static std::wstring WideText(const char* text);

protected:
    // Rows are laid out in the order they are added, and their controls take tab positions in that order. Every
    // panel passed in must be a child of this page. labelText may be null for a field without a caption, such as a
    // check box or a button, which then lines up with the other fields.
    vgui2::Label* AddSection(const char* name, const char* text);
    vgui2::Label* AddRow(const char* labelText, vgui2::Panel* field, vgui2::Panel* trailing = nullptr);
    vgui2::Label* AddNote(const char* name, const char* text);
    // A wrapped line across the whole page that explains the section above it.
    vgui2::Label* AddSectionNote(const char* name, const char* text);
    // A wrapped, highlighted line across the whole page, such as a warning that applying restarts the game.
    vgui2::Label* AddNotice(const char* name, const char* text);

    // Hides or shows the row that holds this panel, and closes up the space it leaves.
    void SetRowShown(vgui2::Panel* member, bool shown);
    bool IsRowShown(vgui2::Panel* member) const;

    // A right-aligned label for a value shown after a slider.
    vgui2::Label* CreateValueLabel(const char* name);


    void PerformLayout() override;
    void Paint() override;
    void OnMouseWheeled(int delta) override;
    void OnThink() override;
    void OnPageShow() override;

private:
    enum class RowKind {
        Section,
        Field,
        Note,
        SectionNote,
        Notice,
    };

    struct Row {
        RowKind kind;
        vgui2::Label* label;
        vgui2::Panel* field;
        vgui2::Panel* trailing;
        bool shown;
        // Laid-out top and height in content coordinates, before scrolling.
        int top;
        int height;
    };

    struct Metrics {
        int inset;
        int gap;
        int rowHeight;
        int sectionHeight;
        int sectionGap;
        int trailingWidth;
        int scrollbarWidth;
        int minimumNoteHeight;
    };

    MESSAGE_FUNC_INT(OnScrollBarMoved, "ScrollBarSliderMoved", position);

    Metrics CurrentMetrics() const;
    int LabelColumnWidth(int width, const Metrics& metrics) const;
    // Places every shown row for a content width and scroll offset, and returns the content height.
    int Arrange(int width, int offset, const Metrics& metrics);
    void ScrollTo(int offset);
    const Row* RowHolding(vgui2::VPANEL panel) const;
    Row* RowOf(vgui2::Panel* member);
    const Row* RowOf(vgui2::Panel* member) const;

    std::vector<Row> m_rows;
    vgui2::ScrollBar* m_scrollBar = nullptr;
    int m_offset = 0;
    int m_contentHeight = 0;
    int m_nextTabPosition = 1;
    vgui2::VPANEL m_lastFocus = 0;
};

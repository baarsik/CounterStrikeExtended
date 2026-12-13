#pragma once

#include <cstdio>
#include <cstring>
#include <string>

// Panel description protocol for the developer VGUI automation toolkit (the engine's vgui_* commands).
//
// The engine asks a panel to describe itself with ipanel()->RequestInfo(panel, new KeyValues(RequestName)).
// The request is answered by the module that owns the panel, so control layouts never cross a module boundary.
// Each control handles the request in its RequestInfo override: it calls its base class first and then adds
// its own fields, so the most-derived role wins. Panel answers every request and never forwards it to its
// parent, and it records its own VPANEL so the engine can reject an answer that a module without this
// protocol forwarded from an ancestor.
//
// KeyValues treats '/' in a key name as a path separator, so field names must not contain it.
namespace vgui2::automation {

inline constexpr char RequestName[] = "AutomationInfo";

// Pointer field: the VPANEL that answered.
inline constexpr char PanelField[] = "panel";
// String field: what the panel is for. See docs/vgui-automation.md for the list of roles.
inline constexpr char RoleField[] = "role";
// Wide string field: the text the user sees on the control.
inline constexpr char TextField[] = "text";
// String field: the command a button sends to its action target when it is clicked.
inline constexpr char CommandField[] = "command";
// Int fields: 0 or 1.
inline constexpr char CheckedField[] = "checked";
inline constexpr char SelectedField[] = "selected";
inline constexpr char EditableField[] = "editable";
inline constexpr char MultilineField[] = "multiline";
inline constexpr char MaskedField[] = "masked";
inline constexpr char VerticalField[] = "vertical";
inline constexpr char SubmenuField[] = "submenu";
// Numeric fields of value controls such as sliders, scroll bars and progress bars.
inline constexpr char ValueField[] = "value";
inline constexpr char MinField[] = "min";
inline constexpr char MaxField[] = "max";
inline constexpr char WindowField[] = "window";
// Int fields of controls that hold items.
inline constexpr char ItemCountField[] = "itemcount";
inline constexpr char ActiveItemField[] = "active";
// Subkey of controls whose items are painted rather than child panels. Its children are named "0", "1", ...
// and carry TextField, SelectedField and a panel-local rectangle in the fields below.
inline constexpr char ItemsField[] = "items";
inline constexpr char ItemXField[] = "x";
inline constexpr char ItemYField[] = "y";
inline constexpr char ItemWideField[] = "w";
inline constexpr char ItemTallField[] = "h";
// Int field of list items: the item's row in the whole list, which stays the same while the list scrolls.
inline constexpr char ItemRowField[] = "row";

// Most items one control reports, which bounds the cost of describing long lists.
inline constexpr int MaxItems = 256;
// Most characters of text one field reports, including the terminator.
inline constexpr int MaxTextLength = 1024;
// Separates the cells of one list row in its text field.
inline constexpr wchar_t CellSeparator[] = L" | ";
// Replaces each character of text the control hides, such as a password.
inline constexpr wchar_t MaskCharacter = L'*';

inline bool IsRequest(const char* name) {
    return name != nullptr && std::strcmp(name, RequestName) == 0;
}

// The name of the index'th child of ItemsField.
struct ItemKey {
    explicit ItemKey(int index) {
        std::snprintf(name, sizeof(name), "%d", index);
    }

    static constexpr int Length = 16;
    char name[Length];
};

// Appends one cell of a list row to the row's text.
inline void AppendCell(std::wstring& row, const wchar_t* cell) {
    if (!row.empty()) {
        row += CellSeparator;
    }
    row += cell != nullptr ? cell : L"";
}

} // namespace vgui2::automation

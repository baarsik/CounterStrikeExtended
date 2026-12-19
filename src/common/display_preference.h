#pragma once

// The display the game window opens on. The engine saves the choice from Options > Video as the display's name and
// its position in SDL's display order, and resolves it again on every start, since SDL display IDs are not stable
// between runs. Shared by the engine and GameUI; depends on neither.

#include "command_safe_text.h"

#include <cstddef>
#include <string>
#include <vector>

namespace cse::display {

// Registry keys holding the saved choice.
inline constexpr char NameKey[] = "DisplayName";
inline constexpr char IndexKey[] = "DisplayIndex";
// No saved choice: the game opens on the system's primary display.
inline constexpr int PrimaryDisplay = -1;
// The longest name the registry keeps: hl.conf values hold 63 bytes and a terminator.
inline constexpr std::size_t MaximumStoredNameBytes = 63;

// A display name as it is saved and compared: command-safe, ASCII (the Windows registry stores the ANSI code page,
// which cannot hold every UTF-8 name) and short enough for the registry. Different names can share a stored form;
// the saved position then picks between them, as it does for identical monitors.
inline std::string StoredName(const std::string& name) {
    constexpr unsigned char FirstNonAscii = 0x80;
    std::string stored = CommandSafeText(name);
    for (char& character : stored) {
        if (static_cast<unsigned char>(character) >= FirstNonAscii) {
            character = '?';
        }
    }
    if (stored.size() > MaximumStoredNameBytes) {
        stored.resize(MaximumStoredNameBytes);
    }
    return stored;
}

struct Preference {
    std::string name;
    int index = PrimaryDisplay;
};

// The position in names (SDL's current display order) of the preferred display, or PrimaryDisplay. A saved name
// wins over a saved position, so the choice follows its monitor when displays are reordered; identical monitors
// share a name, so the saved position picks between them. A display that is no longer connected falls back to
// the primary display rather than to whichever monitor took its position. Names compare in their stored form.
inline int Resolve(const std::vector<std::string>& names, const Preference& preference) {
    const int count = static_cast<int>(names.size());
    const bool indexValid = preference.index >= 0 && preference.index < count;
    if (preference.name.empty()) {
        return indexValid ? preference.index : PrimaryDisplay;
    }
    if (indexValid && StoredName(names[static_cast<std::size_t>(preference.index)]) == preference.name) {
        return preference.index;
    }
    for (int position = 0; position < count; ++position) {
        if (StoredName(names[static_cast<std::size_t>(position)]) == preference.name) {
            return position;
        }
    }
    return PrimaryDisplay;
}

} // namespace cse::display

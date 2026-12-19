#pragma once

#include <string>
#include <vector>

namespace vgui2 {
class ComboBox;
}

// The items of an audio device combo box: the system default first, then each connected playback or recording
// device by name. Names are kept in their command-safe form, which is how the snd_device and voice_device cvars
// save them. A saved device that is not connected stays listed and marked, so the choice is kept until it returns.
class CAudioDeviceChoice {
public:
    CAudioDeviceChoice(vgui2::ComboBox* combo, bool recording);

    // Lists the devices connected now and selects this name, or the system default for an empty name.
    void Prepare(const std::string& selected);
    // The selected device's name, or empty for the system default.
    std::string Selected() const;
    // Whether the selected device is a saved one that is not connected.
    bool SelectedMissing() const;

private:
    vgui2::ComboBox* m_combo;
    bool m_recording;
    std::vector<std::string> m_names;
    bool m_lastMissing = false;
};

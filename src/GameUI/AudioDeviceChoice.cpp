#include "AudioDeviceChoice.h"
#include "OptionsFormPage.h"

#include "ComboBox.h"
#include "../common/command_safe_text.h"

#include <SDL3/SDL_audio.h>
#include <SDL3/SDL_stdinc.h>

#include <algorithm>

namespace {

// The first item follows the system's default device.
constexpr int DefaultDeviceValue = -1;

} // namespace

CAudioDeviceChoice::CAudioDeviceChoice(vgui2::ComboBox* combo, bool recording)
    : m_combo(combo), m_recording(recording) {
}

void CAudioDeviceChoice::Prepare(const std::string& selected) {
    m_names.clear();
    int count = 0;
    SDL_AudioDeviceID* devices = m_recording ? SDL_GetAudioRecordingDevices(&count) :
        SDL_GetAudioPlaybackDevices(&count);
    for (int index = 0; devices && index < count; ++index) {
        const char* name = SDL_GetAudioDeviceName(devices[index]);
        if (name && name[0]) {
            m_names.emplace_back(cse::CommandSafeText(name));
        }
    }
    SDL_free(devices);
    m_lastMissing = !selected.empty() && std::find(m_names.begin(), m_names.end(), selected) == m_names.end();
    if (m_lastMissing) {
        m_names.push_back(selected);
    }

    m_combo->DeleteAllItems();
    COptionsFormPage::AddChoice(m_combo, "#CSEAudio_SystemDefault", DefaultDeviceValue);
    for (std::size_t index = 0; index < m_names.size(); ++index) {
        std::wstring name = COptionsFormPage::WideText(m_names[index].c_str());
        if (m_lastMissing && index + 1 == m_names.size()) {
            name = COptionsFormPage::FormatText("#CSEAudio_DeviceNotConnected", name.c_str());
        }
        COptionsFormPage::AddChoice(m_combo, name.c_str(), static_cast<int>(index));
    }
    const auto found = std::find(m_names.begin(), m_names.end(), selected);
    const int value = selected.empty() || found == m_names.end() ? DefaultDeviceValue :
        static_cast<int>(found - m_names.begin());
    COptionsFormPage::SelectChoice(m_combo, value);
}

std::string CAudioDeviceChoice::Selected() const {
    const int index = COptionsFormPage::ChoiceValue(m_combo, DefaultDeviceValue);
    if (index < 0 || index >= static_cast<int>(m_names.size())) {
        return {};
    }
    return m_names[static_cast<std::size_t>(index)];
}

bool CAudioDeviceChoice::SelectedMissing() const {
    const int index = COptionsFormPage::ChoiceValue(m_combo, DefaultDeviceValue);
    return m_lastMissing && index >= 0 && index + 1 == static_cast<int>(m_names.size());
}

#pragma once

#include "../common/command_safe_text.h"

#include <SDL3/SDL.h>

namespace cse::audio {

inline SDL_AudioDeviceID* ListDevices(bool recording, int& count) {
    return recording ? SDL_GetAudioRecordingDevices(&count) : SDL_GetAudioPlaybackDevices(&count);
}

// The playback or recording device with this name, or SDL's default device when the name is empty or no connected
// device has it. The default device follows the system's choice, including when it changes during the game. The
// name is compared in its command-safe form, which is how Options saves it. SDL's audio subsystem must be
// initialized.
inline SDL_AudioDeviceID FindDevice(const char* name, bool recording) {
    const SDL_AudioDeviceID fallback =
        recording ? SDL_AUDIO_DEVICE_DEFAULT_RECORDING : SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
    if (!name || !name[0]) {
        return fallback;
    }
    int count = 0;
    SDL_AudioDeviceID* devices = ListDevices(recording, count);
    SDL_AudioDeviceID selected = fallback;
    for (int index = 0; devices && index < count; ++index) {
        const char* candidate = SDL_GetAudioDeviceName(devices[index]);
        if (candidate && CommandSafeText(candidate) == name) {
            selected = devices[index];
            break;
        }
    }
    SDL_free(devices);
    return selected;
}

// Whether a physical device is still connected. SDL's default devices always are.
inline bool DeviceConnected(SDL_AudioDeviceID device, bool recording) {
    if (device == SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK || device == SDL_AUDIO_DEVICE_DEFAULT_RECORDING) {
        return true;
    }
    int count = 0;
    SDL_AudioDeviceID* devices = ListDevices(recording, count);
    bool connected = false;
    for (int index = 0; devices && index < count && !connected; ++index) {
        connected = devices[index] == device;
    }
    SDL_free(devices);
    return connected;
}

} // namespace cse::audio

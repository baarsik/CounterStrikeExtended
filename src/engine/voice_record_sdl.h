#ifndef CSE_VOICE_RECORD_SDL_H
#define CSE_VOICE_RECORD_SDL_H

class IVoiceRecord;

namespace cse {

enum class VoiceCapturePolicy {
    DirectSound,
    WaveIn
};

// Private engine factory. Callers retain ownership through IVoiceRecord::Release.
IVoiceRecord* CreateVoiceRecordSDL(int sampleRate, VoiceCapturePolicy policy);

// The recording device that later recorders open, by name as SDL reports it; empty or unknown uses the default
// device. VoiceRecordDeviceName returns the choice the most recent working recorder was created for.
void SetVoiceRecordDevice(const char* name);
const char* VoiceRecordDeviceName();

}

#endif

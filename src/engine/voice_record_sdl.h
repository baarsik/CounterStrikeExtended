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

// The recording device that later recorders open, by name as SDL reports it; empty, unknown or failing to open
// uses the default device.
void SetVoiceRecordDevice(const char* name);

// Whether a new recorder would record somewhere else: the choice changed, the chosen microphone was connected or
// disconnected, or the one recording is gone. False before any recorder has worked, and while the choice resolves
// to a microphone whose recorder could not be created. SDL audio must be initialized for a true answer.
bool VoiceRecordNeedsMove();

}

#endif

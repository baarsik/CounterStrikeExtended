#include "sound.h"
#include "sound_backend_config.h"

int g_fUseDInput;

extern "C" void SetMouseEnable(qboolean) {
}

#if CSE_SOUND_USE_SDL

#include "sdl3_audio_backend.h"
#include "cvar.h"
#include <cstdio>
#include <cstdlib>
#include <string>

extern int snd_blocked;
extern double realtime;
extern cvar_t snd_device;
extern "C" void VOX_ReadSentenceFile();

static cse::SdlAudioBackend audioBackend;
static int snd_buffer_count;
// The snd_device value the open stream was asked for, to notice a new choice.
static std::string openedDeviceName;

extern "C" void Snd_ReleaseBuffer() {
    if (--snd_buffer_count == 0) {
        S_ClearBuffer();
        S_Shutdown();
    }
}

extern "C" void Snd_AcquireBuffer() {
    if (++snd_buffer_count == 1) {
        S_Startup();
    }
}

extern "C" void S_BlockSound() {
    if (++snd_blocked == 1) {
        audioBackend.SetPaused(true);
    }
}

extern "C" void S_UnblockSound() {
    if (--snd_blocked == 0) {
        audioBackend.SetPaused(false);
    }
}

extern "C" void SNDDMA_Shutdown() {
    audioBackend.Close();
    sn.soundalive = false;
    sn.buffer = nullptr;
}

extern "C" qboolean SNDDMA_Init() {
    if (audioBackend.IsOpen()) {
        return true;
    }

    constexpr int engineChannels = 2;
    constexpr int engineSampleBits = 16;
    constexpr int engineMixRate = 11025;
    constexpr int engineDmaRate = 22050;
    sn.channels = engineChannels;
    sn.samplebits = engineSampleBits;
    sn.speed = engineMixRate;
    sn.dmaspeed = engineDmaRate;
    shm = &sn;
#if !defined(_WIN32)
    setenv("PULSE_PROP_application.name", "Half-Life 1", 1);
    setenv("PULSE_PROP_media.role", "game", 1);
#endif

    openedDeviceName = snd_device.string ? snd_device.string : "";
    if (!audioBackend.Open(shm->dmaspeed, shm->channels, cse::AudioRing::PlaybackPolicy::PreserveSamples,
            openedDeviceName.c_str())) {
        std::puts("SDL audio initialization failed.");
        return false;
    }
    shm->soundalive = true;
    shm->splitbuffer = false;
    shm->samples = cse::AudioRing::BufferBytes / cse::AudioRing::BytesPerMonoSample;
    shm->samplepos = 0;
    shm->submission_chunk = 1;
    shm->buffer = audioBackend.Buffer();
    if (!audioBackend.SetPaused(snd_blocked > 0)) {
        SNDDMA_Shutdown();
        return false;
    }
    return true;
}

// Moves the output to the device chosen in snd_device, to the default device while the chosen one is disconnected,
// and back once it returns. Called once a frame by S_Update: a new choice applies at once, connection changes are
// checked about once a second.
extern "C" void SNDDMA_UpdateDevice() {
    constexpr double DeviceCheckSeconds = 1.0;
    static double nextDeviceCheck = 0.0;
    if (fakedma || !audioBackend.IsOpen()) {
        return;
    }
    const char* requested = snd_device.string ? snd_device.string : "";
    const bool changed = openedDeviceName != requested;
    if (!changed && realtime < nextDeviceCheck) {
        return;
    }
    nextDeviceCheck = realtime + DeviceCheckSeconds;
    openedDeviceName = requested;
    if (!audioBackend.NeedsDeviceMove(requested)) {
        return;
    }
    // Reopen the stream directly: the SDL backend never takes the buffer reference that Snd_ReleaseBuffer and
    // Snd_AcquireBuffer count. Channels and their sounds survive. S_Shutdown frees the sentence texts, so read them
    // again, but keep the word tables that playing sentences still use.
    S_ClearBuffer();
    S_Shutdown();
    S_Startup();
    VOX_ReadSentenceFile();
}

extern "C" bool SNDDMA_LockBuffer() {
    return fakedma || audioBackend.LockBuffer();
}

extern "C" void SNDDMA_UnlockBuffer() {
    if (!fakedma) {
        audioBackend.UnlockBuffer();
    }
}

extern "C" void SNDDMA_Submit() {
}

extern "C" int SNDDMA_GetDMAPos() {
    return audioBackend.MonoSamplePosition();
}

#endif

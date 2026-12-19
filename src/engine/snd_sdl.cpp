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
extern "C" void VOX_Init();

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

// Moves the output to the device chosen in snd_device, or back to the default device once the chosen one is
// disconnected. Called once a frame by S_Update; the check for a disconnected device runs about once a second.
extern "C" void SNDDMA_UpdateDevice() {
    constexpr double DeviceCheckSeconds = 1.0;
    static double nextDeviceCheck = 0.0;
    if (fakedma || !audioBackend.IsOpen()) {
        return;
    }
    const char* requested = snd_device.string ? snd_device.string : "";
    bool reopen = openedDeviceName != requested;
    if (!reopen && !openedDeviceName.empty() && realtime >= nextDeviceCheck) {
        nextDeviceCheck = realtime + DeviceCheckSeconds;
        // A disconnected choice falls back to the default device, and returns once it is connected again.
        const bool returned = audioBackend.OpenedDefault() &&
            cse::audio::FindDevice(requested, false) != SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK;
        reopen = !audioBackend.DeviceConnected() || returned;
    }
    if (!reopen) {
        return;
    }
    // Reopen the stream directly: the SDL backend never takes the buffer reference that Snd_ReleaseBuffer and
    // Snd_AcquireBuffer count. Channels and their sounds survive; sentences are reloaded after the shutdown.
    openedDeviceName = requested;
    S_ClearBuffer();
    S_Shutdown();
    S_Startup();
    VOX_Init();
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

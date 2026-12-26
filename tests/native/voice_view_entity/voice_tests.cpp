#include "client.h"
#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "sound.h"
#include "voice.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>

client_state_t cl{};
channel_t channels[MAX_CHANNELS]{};
int total_channels = MAX_CHANNELS;
int sound_started = 1;
float g_SND_VoiceOverdrive = 1.0f;
vec3_t vec3_origin{};

void VoiceSE_StartChannel(int channel);
void VoiceSE_EndChannel(int channel);

namespace {

constexpr int Player = 1;
constexpr int Camera = 200;
constexpr int EntityLimit = 900;
// As in com_model.h, which cannot be included next to the engine's own model.h.
constexpr int NUM_AMBIENTS = 4;
constexpr int VoiceSlot = NUM_AMBIENTS;
constexpr int WeaponSlot = NUM_AMBIENTS + VOICE_NUM_CHANNELS;
constexpr int CameraSlot = WeaponSlot + 1;

int viewMessage = 0;

void Require(bool condition, const char* reason) {
    if (!condition) {
        std::fprintf(stderr, "FAILED: %s\n", reason);
        std::exit(EXIT_FAILURE);
    }
}

} // namespace

int MSG_ReadShort() {
    return viewMessage;
}

void Con_DPrintf(const char*, ...) {}

void Cvar_RegisterVariable(cvar_t*) {}

void Q_memset(void* destination, int value, int count) {
    std::memset(destination, value, static_cast<std::size_t>(count));
}

void Q_strcpy(char* destination, const char* source) {
    std::strcpy(destination, source);
}

void SND_ForceInitMouth(int) {}

void SND_ForceCloseMouth(int) {}

void SND_MoveMouth16(int, short*, int) {}

int Voice_GetOutputData(int, char*, int, int, int) {
    return 0;
}

void Voice_NotifyFreeChannel(int) {}

extern "C" void S_FreeChannel(channel_t* channel) {
    channel->sfx = nullptr;
    channel->entnum = 0;
    channel->entchannel = 0;
}

void S_StartDynamicSound(int entity, int entityChannel, sfx_t* sound, vec_t*, float, float, int, int) {
    channel_t& channel = channels[VoiceSlot + entityChannel - CHAN_NETWORKVOICE_BASE];
    channel.sfx = sound;
    channel.entnum = entity;
    channel.entchannel = entityChannel;
}

#include "actual_functions.inc"

namespace {

void SetView(int entity) {
    viewMessage = entity;
    CL_Parse_SetView();
}

} // namespace

int main() {
    constexpr int FirstVoice = 0;
    constexpr int SecondVoice = 3;
    static sfx_t weapon{};
    cl.max_edicts = EntityLimit;
    SetView(Player);
    VoiceSE_StartChannel(FirstVoice);
    VoiceSE_StartChannel(SecondVoice);
    channels[WeaponSlot].sfx = &weapon;
    channels[WeaponSlot].entnum = Player;
    channels[WeaponSlot].entchannel = CHAN_WEAPON;
    channels[CameraSlot].sfx = &weapon;
    channels[CameraSlot].entnum = Camera;
    channels[CameraSlot].entchannel = CHAN_NETWORKVOICE_BASE + FirstVoice;

    SetView(EntityLimit);
    Require(cl.viewentity == Player && channels[VoiceSlot + FirstVoice].entnum == Player,
        "an invalid view entity changes nothing");

    SetView(Camera);
    Require(cl.viewentity == Camera, "the view moves");
    Require(channels[VoiceSlot + FirstVoice].entnum == Camera && channels[VoiceSlot + SecondVoice].entnum == Camera,
        "playing voices follow the view");
    Require(channels[WeaponSlot].entnum == Player && channels[CameraSlot].entnum == Camera,
        "other sounds stay on their entities");

    channels[CameraSlot].entchannel = CHAN_BODY;
    VoiceSE_EndChannel(FirstVoice);
    Require(!channels[VoiceSlot + FirstVoice].sfx, "a voice that followed the view still stops");
    Require(channels[VoiceSlot + SecondVoice].sfx && channels[WeaponSlot].sfx && channels[CameraSlot].sfx,
        "nothing else stops with it");

    SetView(Player);
    Require(channels[VoiceSlot + SecondVoice].entnum == Player && channels[CameraSlot].entnum == Camera,
        "voices return with the view");
    VoiceSE_EndChannel(SecondVoice);
    Require(!channels[VoiceSlot + SecondVoice].sfx, "the second voice stops as well");
    std::puts("voice view entity passed");
    return EXIT_SUCCESS;
}

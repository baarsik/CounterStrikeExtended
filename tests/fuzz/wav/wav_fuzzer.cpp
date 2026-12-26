// Loads any bytes as a WAV file and plays it through the mixer. The first two bytes choose how it is played.
#include "sound.h"
#include "client.h"
#include "common.h"
#include "conprint.h"
#include "mem.h"
#include "sound_callback.h"
#include "sound_quality.h"
#include "sys.h"
#include "vox_word.h"
#include "zone.h"

#include <algorithm>
#include <cctype>
#include <climits>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <vector>

qboolean GetWavinfo(char* name, byte* wav, int length, wavinfo_t* info);
void ResampleSfx(sfx_t* sound, int inputRate, int inputWidth, byte* data, int dataBytes);
bool S_FlushStaleSoundCaches(cse::sound::MixQuality quality);
extern "C" void Wavstream_Close(int index);
extern "C" void SND_CloseMouth(channel_t* channel);
extern "C" void VOX_TrimStartEndTimes(channel_t* channel, sfxcache_t* cache);
extern "C" int VOX_IFindEmptySentence();
int VOX_FPaintPitchChannelFrom8Offs(portable_samplepair_t* output, channel_t* channel, sfxcache_t* cache, int count,
    int pitch, int timecompress, int offset);
void SND_MoveMouth(channel_t* channel, sfxcache_t* cache, int count);

client_state_t cl{};
channel_t channels[MAX_CHANNELS]{};
wavstream_t wavstreams[MAX_CHANNELS]{};
volatile dma_t* shm = nullptr;
cvar_t hisound{};
cvar_t loadas8bit{};
cvar_t fs_precache_timings{};
int total_channels = 0;
int paintedtime = 0;
float g_SND_VoiceOverdrive = 1.0f;
char* rgpszrawsentence[MAX_SENTENCES]{};
int cszrawsentences = 0;

namespace {
// The names the mixer uses for its own limits.
constexpr int SOUND_VOLUME_LEVELS = 32;
constexpr int SOUND_SAMPLE_VALUES = 256;
constexpr int SOUND_VOLUME_SCALE = 8;
constexpr int MOUTH_AVERAGE_SAMPLES = 10;
constexpr int MOUTH_SAMPLE_STEP = 80;
constexpr int MOUTH_SAMPLE_VARIATION_MASK = 31;
constexpr int MAX_VOX_SENTENCES = 16;
constexpr int MAX_VOX_WORDS = 32;
constexpr int PAINTBUFFER_SAMPLES = 512;

int snd_scaletable[SOUND_VOLUME_LEVELS][SOUND_SAMPLE_VALUES]{};
// Sounds at twice the paint rate fill two places for every tick.
portable_samplepair_t paintbuffer[2 * PAINTBUFFER_SAMPLES]{};
voxword_t rgrgvoxword[MAX_VOX_SENTENCES][MAX_VOX_WORDS]{};
char szsentences[] = "sound/sentences.txt";
char* rgpparseword[MAX_VOX_WORDS]{};
char voxcomma[] = "_comma";
char voxperiod[] = "_period";

enum Options : unsigned {
    Stream = 1 << 0,
    HighQuality = 1 << 1,
    Load8Bit = 1 << 2,
    PaintRateOnly = 1 << 3,
    Pitched = 1 << 4,
    MovesMouth = 1 << 5,
    LosesCache = 1 << 6,
    UnmappedFile = 1 << 7,
    Sentence = 1 << 8,
    ChangesSettings = 1 << 9,
};

constexpr std::size_t OptionBytes = 2;
constexpr int PaintRate = 11025;
constexpr int Volume = 200;
constexpr int Pitch = 130;
constexpr int MouthEntity = 1;
constexpr int SentenceStart = 5;
constexpr int SentenceEnd = 95;
constexpr int SentenceCompression = 30;
// Enough to play the first part of a stream and to continue with the next one.
constexpr int PaintPasses = 72;
constexpr int SettingsChangePass = 1;
constexpr int CacheLossInterval = 3;
// The engine closes with a message when a sound does not fit into its memory.
constexpr int MaximumCacheBytes = 256 * 1024;

struct FileState {
    const byte* bytes = nullptr;
    int length = 0;
    int position = 0;
    bool open = false;
    bool borrowed = false;
    bool mapped = false;
} file;

dma_t playback{};
sfx_t sounds[2]{};
cl_entity_t entities[MouthEntity + 1]{};
std::vector<std::unique_ptr<byte[]>> temporaryBuffers;
int liveCaches = 0;
cse::sound::MixQuality quality = cse::sound::MixQuality::Classic;

void Check(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "%s\n", message);
        std::abort();
    }
}

short NativeLittleShort(short value) {
    return value;
}
}

cl_entity_t* cl_entities = entities;
short (*LittleShort)(short) = NativeLittleShort;

cse::sound::MixQuality S_MixQuality() {
    return quality;
}

[[noreturn]] void Sys_Error(const char*, ...) {
    throw std::runtime_error("Sys_Error");
}

void* Cache_Check(cache_user_t* user) {
    return user->data;
}

void* Cache_Alloc(cache_user_t* user, int size, const char*) {
    Check(user->data == nullptr && size > 0, "A cache is allocated once and with a size");
    if (size > MaximumCacheBytes) {
        Sys_Error("Cache_Alloc: out of memory");
    }
    user->data = std::malloc(static_cast<std::size_t>(size));
    Check(user->data != nullptr, "Out of memory");
    ++liveCaches;
    return user->data;
}

void Cache_Free(cache_user_t* user) {
    Check(user->data != nullptr, "Only a cache in use is freed");
    std::free(user->data);
    user->data = nullptr;
    --liveCaches;
}

FileHandle_t FS_Open(const char*, const char*) {
    Check(!file.open, "The file is opened once");
    file.open = true;
    file.position = 0;
    return &file;
}

void FS_Close(FileHandle_t handle) {
    Check(handle == &file && file.open && !file.borrowed, "Only an open file is closed");
    file.open = false;
}

void* FS_GetReadBuffer(FileHandle_t, int* size) {
    *size = file.length;
    if (!file.mapped) {
        return nullptr;
    }
    file.borrowed = true;
    return const_cast<byte*>(file.bytes);
}

void FS_ReleaseReadBuffer(FileHandle_t, void*) {
    file.borrowed = false;
}

unsigned int FS_Size(FileHandle_t) {
    return static_cast<unsigned int>(file.length);
}

void FS_Seek(FileHandle_t, int position, FileSystemSeek_t) {
    Check(position >= 0 && position <= file.length, "The loader stays inside the file");
    file.position = position;
}

int FS_Read(void* output, int size, int, FileHandle_t) {
    Check(size >= 0, "The size of a read is positive");
    const int copied = (std::min)(size, file.length - file.position);
    if (copied > 0) {
        std::memcpy(output, file.bytes + file.position, static_cast<std::size_t>(copied));
    }
    file.position += copied;
    return copied;
}

void* Hunk_TempAlloc(int size) {
    Check(size > 0, "A temporary buffer has a size");
    temporaryBuffers.push_back(std::make_unique<byte[]>(static_cast<std::size_t>(size)));
    return temporaryBuffers.back().get();
}

byte* COM_LoadStackFile(char*, void*, int, int*) {
    return nullptr;
}

byte* COM_LoadFileForMe(char*, int*) {
    return nullptr;
}

void* Mem_Malloc(std::size_t bytes) {
    return std::malloc(bytes);
}

void Mem_Free(void* buffer) {
    std::free(buffer);
}

sfxcache_t* VoiceSE_GetSFXCache(sfx_t*) {
    return nullptr;
}

int VoiceSE_GetSoundDataCallback(sfxcache_t*, char*, int, int, int) {
    return 0;
}

extern "C" void VoiceSE_NotifyFreeChannel(int) {}

extern "C" char* VOX_LookupString(char*, int*) {
    return nullptr;
}

sfx_t* S_FindName(char*, int*) {
    return nullptr;
}

void Q_memset(void* destination, int value, int count) {
    std::memset(destination, value, static_cast<std::size_t>(count));
}

void Q_memcpy(void* destination, const void* source, int count) {
    std::memcpy(destination, source, static_cast<std::size_t>(count));
}

void Q_strcpy(char* destination, const char* source) {
    std::strcpy(destination, source);
}

void Q_strncpy(char* destination, const char* source, int count) {
    std::strncpy(destination, source, static_cast<std::size_t>(count));
}

int Q_strncmp(const char* first, const char* second, int count) {
    return std::strncmp(first, second, static_cast<std::size_t>(count));
}

int Q_strlen(const char* text) {
    return static_cast<int>(std::strlen(text));
}

int Q_atoi(const char* text) {
    return std::atoi(text);
}

void Con_Printf(const char*, ...) {}

void Con_DPrintf(const char*, ...) {}

double Sys_FloatTime() {
    return 0;
}

#include "owned_helpers.inc"
#include "player.inc"

namespace {
bool Has(unsigned options, Options option) {
    return (options & option) != 0;
}

void Reset(unsigned options) {
    cl = {};
    cl.max_edicts = static_cast<int>(std::size(entities));
    std::fill(std::begin(entities), std::end(entities), cl_entity_t{});
    std::fill(std::begin(sounds), std::end(sounds), sfx_t{});
    std::fill(&rgrgvoxword[0][0], &rgrgvoxword[0][0] + MAX_VOX_SENTENCES * MAX_VOX_WORDS, voxword_t{});
    channels[0] = {};
    wavstreams[0] = {};
    total_channels = 1;
    paintedtime = 0;
    playback = {};
    playback.speed = PaintRate;
    shm = &playback;
    quality = Has(options, HighQuality) ? cse::sound::MixQuality::High : cse::sound::MixQuality::Classic;
    hisound.value = Has(options, PaintRateOnly) ? 0.0f : 1.0f;
    loadas8bit.value = Has(options, Load8Bit) ? 1.0f : 0.0f;
    SND_InitScaletable();
    S_ForgetUnloadableSounds();
}

// The same steps as S_StartDynamicSound, and VOX_LoadSound for a sentence of two words.
bool Start(unsigned options) {
    const bool stream = Has(options, Stream);
    channel_t& channel = channels[0];
    std::strcpy(sounds[0].name, stream ? "*sound.wav" : "sound.wav");
    std::strcpy(sounds[1].name, "sound.wav");
    channel.leftvol = Volume;
    channel.rightvol = Volume;
    channel.pitch = PITCH_NORM;
    channel.isentence = -1;
    channel.entchannel = stream ? CHAN_STREAM : CHAN_AUTO;
    if (Has(options, MovesMouth)) {
        channel.entnum = MouthEntity;
        channel.entchannel = stream ? CHAN_STREAM : CHAN_VOICE;
    }
    const sfxcache_t* loaded = S_LoadSound(&sounds[0], &channel);
    if (loaded == nullptr) {
        return false;
    }
    channel.sfx = &sounds[0];
    channel.end = loaded->length + paintedtime;
    if (!stream && Has(options, Sentence)) {
        VOX_MakeSingleWordSentence(&channel, PITCH_NORM);
        voxword_t* words = rgrgvoxword[channel.isentence];
        words[0].start = SentenceStart;
        words[0].end = SentenceEnd;
        words[0].timecompress = SentenceCompression;
        words[0].pitch = Has(options, Pitched) ? Pitch : PITCH_NORM;
        words[0].fKeepCached = 0;
        words[1] = words[0];
        words[1].sfx = &sounds[1];
    } else if (!stream && Has(options, Pitched)) {
        VOX_MakeSingleWordSentence(&channel, Pitch);
    }
    VOX_TrimStartEndTimes(&channel, static_cast<sfxcache_t*>(sounds[0].cache.data));
    return true;
}

// The same steps as S_PaintChannels, without the room effects.
void Play(unsigned options) {
    for (int pass = 0; pass < PaintPasses && channels[0].sfx != nullptr; ++pass) {
        const int end = paintedtime + PAINTBUFFER_SAMPLES;
        std::fill(std::begin(paintbuffer), std::end(paintbuffer), portable_samplepair_t{});
        S_MixChannelsToPaintbuffer(end, 0, 0);
        if (hisound.value > 0.0f) {
            S_MixChannelsToPaintbuffer(end, 1, 0);
        }
        paintedtime = end;
        temporaryBuffers.clear();
        if (Has(options, ChangesSettings) && pass == SettingsChangePass) {
            hisound.value = 1.0f - hisound.value;
            S_FlushStaleSoundCaches(quality);
        }
        sfx_t* sound = channels[0].sfx;
        if (Has(options, LosesCache) && pass % CacheLossInterval == 0 && sound != nullptr
            && sound->cache.data != nullptr) {
            Cache_Free(&sound->cache);
        }
    }
}

void Stop() {
    if (channels[0].sfx != nullptr) {
        S_FreeChannel(&channels[0]);
    }
    for (sfx_t& sound : sounds) {
        if (sound.cache.data != nullptr) {
            Cache_Free(&sound.cache);
        }
    }
    S_FlushStaleSoundCaches(quality);
    temporaryBuffers.clear();
    Check(!file.open && liveCaches == 0, "The file is closed and the memory is free after a sound");
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size < OptionBytes) {
        return 0;
    }
    const unsigned options = data[0] | static_cast<unsigned>(data[1]) << CHAR_BIT;
    file = {};
    file.bytes = data + OptionBytes;
    file.length = static_cast<int>(size - OptionBytes);
    file.mapped = !Has(options, UnmappedFile);
    Reset(options);
    try {
        if (Start(options)) {
            Play(options);
        }
    } catch (const std::runtime_error&) {
        // The engine closes with a message.
    }
    Stop();
    return 0;
}

#include "sound.h"
#include "client.h"
#include "common.h"
#include "conprint.h"
#include "sound_callback.h"
#include "sound_quality.h"
#include "vox_word.h"

#include <algorithm>
#include <climits>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>
#include <string>
#include <vector>

client_state_t cl{};
channel_t channels[MAX_CHANNELS]{};
wavstream_t wavstreams[MAX_CHANNELS]{};
volatile dma_t* shm = nullptr;
cvar_t hisound{};
int total_channels = 0;
int paintedtime = 0;
float g_SND_VoiceOverdrive = 1.0f;

namespace {
constexpr int MAX_VOX_SENTENCES = 16;
constexpr int MAX_VOX_WORDS = 32;
voxword_t rgrgvoxword[MAX_VOX_SENTENCES][MAX_VOX_WORDS]{};

void Require(bool condition, const std::string& reason) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", reason.c_str());
        std::exit(EXIT_FAILURE);
    }
}

std::uint32_t randomState = 1;
cl_entity_t entities[2]{};
}

cl_entity_t* cl_entities = entities;

int RandomLong(int low, int high) {
    randomState = randomState * 1664525u + 1013904223u;
    return low + static_cast<int>((randomState >> 8) % static_cast<std::uint32_t>(high - low + 1));
}

void Con_DPrintf(const char*, ...) {}

void Con_SafePrintf(const char*, ...) {}

void Q_memset(void* destination, int value, int count) {
    std::memset(destination, value, static_cast<std::size_t>(count));
}

int VoiceSE_GetSoundDataCallback(sfxcache_t*, char*, int, int, int) {
    return 0;
}

void Cvar_RegisterVariable(cvar_t*) {}

void Cvar_SetValue(const char* name, float value);

sfxcache_t* S_LoadSound(sfx_t* sound, channel_t*) {
    return static_cast<sfxcache_t*>(sound->cache.data);
}

extern "C" void S_FreeChannel(channel_t* channel) {
    channel->sfx = nullptr;
}

qboolean S_CheckWavEnd(channel_t* channel, sfxcache_t**, int, int) {
    S_FreeChannel(channel);
    return TRUE;
}

#include "actual_mixer.inc"

void Cvar_SetValue(const char* name, float value) {
    for (cvar_t* variable : {&sxdly_delay, &sxdly_feedback, &sxdly_lp, &sxste_delay, &sxrvb_size, &sxrvb_feedback,
            &sxrvb_lp, &sxmod_lowpass, &sxmod_mod}) {
        if (!std::strcmp(variable->name, name)) {
            variable->value = value;
            return;
        }
    }
    Require(false, std::string("unknown variable ") + name);
}

namespace {
constexpr int PaintRate = 11025;
constexpr int BlockSamples = PAINTBUFFER_SAMPLES;
constexpr int FullVolume = 200;
constexpr int NormalPitch = 100;
constexpr int CustomRoom = 100;

dma_t device{};
sfx_t sound{};

struct FreeBlock {
    void operator()(void* block) const {
        std::free(block);
    }
};
using CacheBlock = std::unique_ptr<sfxcache_t, FreeBlock>;

struct Word {
    int pitch = NormalPitch;
    int start = 0;
    int end = 100;
    int compression = 0;
};

// The block ends at the last sample, so any later read is out of bounds.
CacheBlock MakeCache(int length, int width) {
    const std::size_t bytes = offsetof(sfxcache_t, data) + static_cast<std::size_t>(length) * width;
    auto* cache = static_cast<sfxcache_t*>(std::calloc(1, (std::max)(bytes, sizeof(sfxcache_t))));
    if (bytes < sizeof(sfxcache_t)) {
        std::free(cache);
        cache = static_cast<sfxcache_t*>(std::malloc(bytes));
        std::memset(static_cast<void*>(cache), 0, bytes);
    }
    cache->length = length;
    cache->loopstart = -1;
    cache->speed = PaintRate;
    cache->width = width;
    cache->stereo = 0;
    return CacheBlock(cache);
}

void Fill(sfxcache_t* cache, int value) {
    std::memset(cache->data, value, static_cast<std::size_t>(cache->length) * cache->width);
}

// Speech-like content: noise bursts between quiet gaps.
void FillWithBursts(sfxcache_t* cache) {
    for (int index = 0; index < cache->length * cache->width; ++index) {
        const bool quiet = index % 97 > 80;
        cache->data[index] = static_cast<byte>(quiet ? RandomLong(0, 2) : RandomLong(0, 255));
    }
}

channel_t* Start(sfxcache_t* cache, int pitch, const Word* word) {
    sound.cache.data = cache;
    channel_t* channel = &channels[0];
    std::memset(static_cast<void*>(channel), 0, sizeof(*channel));
    total_channels = 1;
    channel->sfx = &sound;
    channel->leftvol = FullVolume;
    channel->rightvol = FullVolume / 2;
    channel->pitch = pitch;
    channel->entnum = 1;
    channel->entchannel = CHAN_VOICE;
    channel->end = paintedtime + cache->length;
    channel->isentence = -1;
    if (word) {
        channel->isentence = 0;
        voxword_t& entry = rgrgvoxword[0][0];
        entry = {};
        entry.volume = 100;
        entry.pitch = word->pitch;
        entry.start = word->start;
        entry.end = word->end;
        entry.timecompress = word->compression;
        entry.sfx = &sound;
        VOX_TrimStartEndTimes(channel, cache);
    }
    return channel;
}

void Mix() {
    std::memset(paintbuffer, 0, sizeof(paintbuffer));
    S_MixChannelsToPaintbuffer(paintedtime + BlockSamples, 0, 0);
    paintedtime += BlockSamples;
}

void ResetEffects(int speed) {
    SX_Free();
    device.speed = speed;
    device.dmaspeed = speed;
    randomState = 1;
    SX_Init();
    sxroom_type.value = CustomRoom;
    for (cvar_t* variable : {&sxdly_delay, &sxste_delay, &sxrvb_size, &sxmod_lowpass, &sxmod_mod}) {
        variable->value = 0.0f;
    }
    sxdly_feedback.value = 0.2f;
    sxrvb_feedback.value = 0.7f;
}

void FillPaint() {
    for (portable_samplepair_t& pair : paintbuffer) {
        pair.left = RandomLong(-9000, 9000);
        pair.right = RandomLong(-9000, 9000);
    }
}

std::uint64_t hash = 1469598103934665603ull;

void HashPaint(int pairs) {
    for (int index = 0; index < pairs; ++index) {
        for (const int value : {paintbuffer[index].left, paintbuffer[index].right}) {
            hash = (hash ^ static_cast<std::uint32_t>(value)) * 1099511628211ull;
        }
    }
}

void HashChannel(const channel_t* channel) {
    for (const int value : {channel->pos, channel->end - paintedtime, channel->sfx ? 1 : 0}) {
        hash = (hash ^ static_cast<std::uint32_t>(value)) * 1099511628211ull;
    }
}

void TestReference() {
    constexpr int maximumBlocks = 40;
    for (const int length : {3000, 777, 4096}) {
        for (const int width : {1, 2}) {
            const CacheBlock cache = MakeCache(length, width);
            FillWithBursts(cache.get());
            for (const int pitch : {100, 1, 50, 95, 120, 255}) {
                for (const Word& word : {Word{100, 0, 100, 0}, Word{80, 0, 100, 25}, Word{100, 0, 100, 50},
                        Word{130, 10, 90, 0}, Word{100, 20, 70, 0}, Word{140, 5, 95, 30}, Word{100, 0, 100, 99}}) {
                    if (pitch + word.pitch <= NormalPitch) {
                        continue;
                    }
                    channel_t* channel = Start(cache.get(), pitch, &word);
                    for (int block = 0; block < maximumBlocks && channel->sfx; ++block) {
                        Mix();
                        HashPaint(BlockSamples);
                        HashChannel(channel);
                    }
                }
            }
            channel_t* channel = Start(cache.get(), NormalPitch, nullptr);
            while (channel->sfx) {
                Mix();
                HashPaint(BlockSamples);
            }
        }
    }
    for (const float quality : {0.0f, 1.0f}) {
        hisound.value = quality;
        for (int room = 0; room < CSXROOM; ++room) {
            ResetEffects(PaintRate);
            sxroom_type.value = static_cast<float>(room);
            constexpr int effectBlocks = 12;
            for (int block = 0; block < effectBlocks; ++block) {
                // The next room type starts from the lines of this one.
                if (block == effectBlocks / 2) {
                    sxroom_type.value = static_cast<float>((room + 7) % CSXROOM);
                }
                FillPaint();
                SX_RoomFX(BlockSamples << static_cast<int>(quality), 1, 1);
                HashPaint(BlockSamples * 2);
            }
        }
    }
    constexpr std::uint64_t recordedHash = 0x0b68c86b9d8f8432ull;
    if (hash != recordedHash) {
        std::fprintf(stderr, "painted hash %016llx\n", static_cast<unsigned long long>(hash));
    }
    Require(hash == recordedHash, "valid sounds paint the recorded samples");
}

void TestDelays() {
    constexpr float infinity = std::numeric_limits<float>::infinity();
    constexpr float notNumber = std::numeric_limits<float>::quiet_NaN();
    for (const float quality : {0.0f, 1.0f}) {
        hisound.value = quality;
        for (cvar_t* variable : {&sxdly_delay, &sxste_delay, &sxrvb_size}) {
            for (const float delay : {-0.01f, -1.0f, -1e30f, -infinity, notNumber, infinity, 1e30f, 5.0f, 0.4f,
                    1e-9f}) {
                ResetEffects(PaintRate);
                // From an unused line, and from one that is already running.
                for (const float value : {delay, 0.05f, delay}) {
                    variable->value = value;
                    for (int block = 0; block < 4; ++block) {
                        FillPaint();
                        const portable_samplepair_t before = paintbuffer[BlockSamples - 1];
                        SX_RoomFX(BlockSamples, 1, 1);
                        const portable_samplepair_t after = paintbuffer[BlockSamples - 1];
                        Require(value > 0.0f || (before.left == after.left && before.right == after.right),
                            "a delay that is not positive turns the effect off");
                    }
                }
            }
        }
    }
}

void TestRates() {
    constexpr int fasterRate = PaintRate * 4;
    for (cvar_t* variable : {&sxdly_delay, &sxste_delay, &sxrvb_size}) {
        for (const bool viaDevice : {false, true}) {
            hisound.value = 0.0f;
            ResetEffects(PaintRate);
            variable->value = 0.3f;
            for (int block = 0; block < 12; ++block) {
                if (block == 4) {
                    hisound.value = viaDevice ? 0.0f : 1.0f;
                    device.speed = viaDevice ? fasterRate : PaintRate;
                    variable->value = 0.31f;
                }
                FillPaint();
                SX_RoomFX(BlockSamples, 1, 1);
            }
        }
    }
    hisound.value = 0.0f;
}

void TestPitch() {
    const CacheBlock cache = MakeCache(300, 1);
    Fill(cache.get(), 60);
    for (const int wordPitch : {-50, 1, 5, 9999999, INT_MAX}) {
        for (const int pitch : {1, 50, 100}) {
            const Word word{wordPitch, 0, 100, 0};
            Start(cache.get(), pitch, &word);
            for (int block = 0; block < 4; ++block) {
                Mix();
            }
        }
    }
    const Word stopped{1, 0, 100, 0};
    const channel_t* channel = Start(cache.get(), 50, &stopped);
    Mix();
    Require(channel->pos >= 0 && paintbuffer[0].left != 0, "a pitch below zero still plays forward");
}

void TestCompression() {
    for (const int length : {1, 5, 7, 8, 9, 100, 5000}) {
        const CacheBlock cache = MakeCache(length, 1);
        for (const int value : {60, 0}) {
            Fill(cache.get(), value);
            for (const int compression : {1, 50, 99, 100, 101, 5000, 9999999, INT_MAX}) {
                const Word word{120, 0, 100, compression};
                Start(cache.get(), NormalPitch, &word);
                for (int block = 0; block < 12; ++block) {
                    Mix();
                }
                Require(channels[0].sfx == nullptr, "a compressed word ends");
            }
        }
    }
}

void TestLongWord() {
    // 2^23 samples is where 24.8 fixed point leaves a 32-bit integer.
    constexpr int length = (1 << 23) + (1 << 20);
    const CacheBlock cache = MakeCache(length, 1);
    Fill(cache.get(), 0);
    const Word word{101, 99, 100, 0};
    channel_t* channel = Start(cache.get(), NormalPitch, &word);
    Require(channel->pos > (1 << 23), "the word starts past the 32-bit limit");
    cache->data[channel->pos + 10] = 60;
    const int start = channel->pos;
    Mix();
    Require(channel->pos > start && channel->pos < start + 2 * BlockSamples, "the position keeps advancing");
    Require(std::any_of(paintbuffer, paintbuffer + BlockSamples, [](const portable_samplepair_t& pair) {
        return pair.left != 0;
    }), "the samples at the start position are painted");
}

void TestTrimming() {
    for (const int width : {1, 2}) {
        // Nothing is quiet, so trimming moves the start but keeps the end time.
        const CacheBlock cache = MakeCache(1000, width);
        Fill(cache.get(), 60);
        const Word word{100, 50, 100, 0};
        channel_t* channel = Start(cache.get(), NormalPitch, &word);
        Require(channel->pos == 500, "the word starts half way");
        Mix();
        Require(paintbuffer[499].left != 0 && paintbuffer[500].left == 0 && paintbuffer[BlockSamples - 1].left == 0,
            "the time after the last sample is silent");
        Require(channel->sfx && channel->pos == 500 + BlockSamples, "the channel keeps its time");
        Mix();
        Require(channel->sfx == nullptr, "the channel ends at its own end");
    }
    for (const int length : {1, 2, 50, 99, 101}) {
        const CacheBlock cache = MakeCache(length, 1);
        for (const int value : {0, 60}) {
            Fill(cache.get(), value);
            for (const Word& word : {Word{100, 0, 99, 0}, Word{100, 1, 99, 0}, Word{120, 98, 99, 0},
                    Word{100, 99, 100, 0}}) {
                Start(cache.get(), NormalPitch, &word);
                Mix();
                Mix();
            }
        }
    }
}
}

int main(int argumentCount, char** arguments) {
    Require(argumentCount == 2, "one test case is required");
    const std::string test = arguments[1];
    shm = &device;
    device.speed = PaintRate;
    device.dmaspeed = PaintRate;
    cl.max_edicts = 2;
    SND_InitScaletable();
    if (test == "reference") {
        TestReference();
    } else if (test == "delays") {
        TestDelays();
    } else if (test == "rates") {
        TestRates();
    } else if (test == "pitch") {
        TestPitch();
    } else if (test == "compression") {
        TestCompression();
    } else if (test == "long-word") {
        TestLongWord();
    } else if (test == "trimming") {
        TestTrimming();
    } else {
        Require(false, "unknown test case");
    }
    SX_Free();
    std::printf("PASS %s\n", test.c_str());
}

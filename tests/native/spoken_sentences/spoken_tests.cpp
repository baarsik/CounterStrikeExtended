#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <string>

#if !defined(_WIN32)
#define _snprintf std::snprintf
#endif
#define CSE_SOUND_USE_SDL 1
#define Q_strncpy std::strncpy
#define Q_strcmp std::strcmp
#define Q_strlen(text) static_cast<int>(std::strlen(text))

constexpr int MAX_SENTENCES = 2048;
constexpr int SOUND_NAME_BYTES = 64;
constexpr int CHAN_AUTO = 0;
constexpr int CHAN_STATIC = 6;
constexpr int PITCH_NORM = 100;
constexpr float VOL_NORM = 1.0f;
constexpr char CHAR_SENTENCE = '!';

struct Variable {
    float value;
};
struct sfx_t {
    std::string name;
};
struct portable_samplepair_t {
    int left;
    int right;
};
struct ClientState {
    int viewentity;
};

// On the heap, so that the sanitizer sees a write past the last entry.
std::unique_ptr<char*[]> sentences(new char*[MAX_SENTENCES]());
#define rgpszrawsentence sentences
int cszrawsentences = 0;
Variable nosound{0.0f};
Variable speak_enable{1.0f};
int sound_started = 1;
int paintedtime = 0;
ClientState cl{7};
portable_samplepair_t paintbuffer[512];
float listener_origin[3];
float vec3_origin[3];

namespace {
std::string argument;
bool failPrecache = false;
int dynamicSounds = 0;
int staticSounds = 0;
int messages = 0;
sfx_t sound;
std::string spokenText;

void Check(bool condition, const char* reason) {
    if (!condition) {
        std::fprintf(stderr, "FAIL: %s\n", reason);
        std::exit(EXIT_FAILURE);
    }
}

int Cmd_Argc() {
    return 2;
}

const char* Cmd_Argv(int) {
    return argument.c_str();
}

void Con_Printf(const char*, ...) {
    ++messages;
}

int RandomLong(int low, int) {
    return low;
}

std::uint64_t SDL_GetTicks() {
    return 0;
}

void SX_RoomFX(int, int, int) {}

void S_PaintChannels(int) {}

sfx_t* S_FindName(const char* name, int*) {
    Check(std::strlen(name) < SOUND_NAME_BYTES, "a long name would end the process");
    sound.name = name;
    return &sound;
}

sfx_t* S_PrecacheSound(char* name) {
    return failPrecache ? nullptr : S_FindName(name, nullptr);
}

void RecordSentence() {
    spokenText.clear();
    if (sound.name == "!xxtestxx") {
        const char* sentence = rgpszrawsentence[cszrawsentences - 1];
        Check(std::strcmp(sentence, "xxtestxx") == 0, "the text is listed under its temporary name");
        spokenText = sentence + std::strlen(sentence) + 1;
    }
}

void S_StartDynamicSound(int entity, int channel, sfx_t*, float*, float, float, int, int) {
    Check(entity == cl.viewentity && channel == -1, "speech plays on the listener");
    ++dynamicSounds;
    RecordSentence();
}

void S_StartStaticSound(int entity, int channel, sfx_t*, float*, float, float, int, int) {
    Check(entity == cl.viewentity && channel == CHAN_STATIC, "reliable speech plays on the static channel");
    ++staticSounds;
    RecordSentence();
}
}

#include "actual_commands.inc"

namespace {
// Runs one command and reports whether it started a sound.
bool Speak(void (*command)(), const std::string& text) {
    argument = text;
    const int started = dynamicSounds + staticSounds;
    const int count = cszrawsentences;
    messages = 0;
    command();
    Check(cszrawsentences == count, "the sentence count is restored");
    Check(count == MAX_SENTENCES || rgpszrawsentence[count] == nullptr, "no pointer to the command's buffer remains");
    const bool played = dynamicSounds + staticSounds == started + 1;
    Check(played ? messages == 0 : messages == 1, "a refused command prints one message");
    return played;
}

void TestCommand(void (*command)()) {
    cszrawsentences = 10;
    Check(Speak(command, "hello world") && spokenText == "hello world", "text is spoken");
    Check(Speak(command, "(p120) go%s") && spokenText == "(p120) go%s", "text is not a format");
    Check(Speak(command, "!HG_ALERT0") && sound.name == "!HG_ALERT0", "a named sentence is spoken");
    // The name and a separator leave 246 of the 255 characters.
    Check(Speak(command, std::string(400, 't')) && spokenText == std::string(246, 't'), "long text is cut");

    Check(Speak(command, "!" + std::string(SOUND_NAME_BYTES - 2, 'n')), "the longest name is accepted");
    Check(!Speak(command, "!" + std::string(SOUND_NAME_BYTES - 1, 'n')), "a longer name is refused");
    Check(!Speak(command, "!" + std::string(400, 'n')), "a name past the buffer is refused");

    failPrecache = true;
    Check(!Speak(command, "hello"), "a failed precache is reported");
    failPrecache = false;

    cszrawsentences = MAX_SENTENCES - 1;
    Check(Speak(command, "last") && spokenText == "last", "the last free entry is used");
    cszrawsentences = MAX_SENTENCES;
    Check(!Speak(command, "full"), "a full table is not extended");
    Check(Speak(command, "!HG_ALERT0"), "named sentences do not need a free entry");
}
}

int main() {
    TestCommand(S_Say);
    TestCommand(S_Say_Reliable);
    Check(dynamicSounds == staticSounds, "both commands accept the same input");
    std::puts("PASS spoken text, sentence names and full sentence tables");
}

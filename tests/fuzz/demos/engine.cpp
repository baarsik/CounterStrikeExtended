// The parts of the engine around cl_demo.cpp: files in memory, commands, and receivers that use what a demo holds.
#include "engine.h"

#include "client.h"
#include "cl_demo.h"
#include "cmd.h"
#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "DemoPlayerWrapper.h"
#include "filesystem.h"
#include "gl_model.h"
#include "host.h"
#include "mem.h"
#include "net.h"
#include "shake.h"
#include "sound.h"
#include "sys.h"
#include "tmessage.h"
#include "../common/user_data_directory.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace {
constexpr int MessageBytes = 65536;
constexpr int ConsoleLineBytes = 4096;
// More than any demo here needs. A write past it fails as on a full disk.
constexpr std::size_t MaxFileBytes = 256 * 1024;
constexpr int DemoMessageBytes = 512;

byte messageBuffer[MessageBytes];

struct OpenedFile {
    std::string name;
    std::size_t position;
};

OpenedFile* Opened(FileHandle_t file) {
    return static_cast<OpenedFile*>(file);
}

int KeepLong(int value) {
    return value;
}

float KeepFloat(float value) {
    return value;
}

// Uses every byte, so that the memory checks see a text or a block that is too short.
void Use(const void* data, std::size_t size) {
    static volatile unsigned int sum;
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    for (std::size_t index = 0; index < size; ++index) {
        sum = sum + bytes[index];
    }
}

void UseText(const char* text) {
    Use(text, std::strlen(text));
}

// As in the installed app. The demo commands then rename and delete through the file system below and not on the disk.
bool UseUserDataDirectory() {
#if defined(_WIN32)
    return _putenv_s(cse::user_data::EnvironmentVariable, "user-data") == 0;
#else
    return setenv(cse::user_data::EnvironmentVariable, "user-data", 1) == 0;
#endif
}
} // namespace

std::map<std::string, std::vector<std::uint8_t>> stand_in::files;
std::vector<std::string> stand_in::arguments;

client_state_t cl;
client_static_t cls;
cmd_source_t cmd_source;
sizebuf_t net_message;
netadr_t net_from;
double realtime;
int host_framecount;
float scr_con_current;
float scr_fov_value;
const char com_empty_string[] = "";
char com_gamedir[GAME_DIRECTORY_BYTES];
char gpszVersionString[32];
char* rgpszrawsentence[MAX_SENTENCES];
int cszrawsentences;
int (*LittleLong)(int) = KeepLong;
float (*LittleFloat)(float) = KeepFloat;
extern char gDemoMessageBuffer[DemoMessageBytes];

constexpr int DEMO_MESSAGE_BYTES = DemoMessageBytes;

#include "demo_helpers.inc"

// Files.
FileHandle_t FS_OpenPathID(const char* name, const char* options, const char*) {
    const auto found = stand_in::files.find(name);
    if (options[0] == 'w') {
        stand_in::files[name].clear();
    } else if (found == stand_in::files.end()) {
        return nullptr;
    }
    return new OpenedFile{name, 0};
}

FileHandle_t FS_Open(const char* name, const char* options) {
    return FS_OpenPathID(name, options, nullptr);
}

void FS_Close(FileHandle_t file) {
    delete Opened(file);
}

int FS_Read(void* output, int size, int, FileHandle_t file) {
    OpenedFile& opened = *Opened(file);
    const std::vector<std::uint8_t>& bytes = stand_in::files[opened.name];
    if (size <= 0 || opened.position >= bytes.size()) {
        return 0;
    }
    const std::size_t count = std::min(static_cast<std::size_t>(size), bytes.size() - opened.position);
    std::memcpy(output, bytes.data() + opened.position, count);
    opened.position += count;
    return static_cast<int>(count);
}

int FS_Write(const void* input, int size, int, FileHandle_t file) {
    OpenedFile& opened = *Opened(file);
    if (size <= 0) {
        return 0;
    }
    Use(input, static_cast<std::size_t>(size));
    const std::size_t end = opened.position + static_cast<std::size_t>(size);
    if (end > MaxFileBytes) {
        return 0;
    }
    std::vector<std::uint8_t>& bytes = stand_in::files[opened.name];
    if (bytes.size() < end) {
        bytes.resize(end);
    }
    std::memcpy(bytes.data() + opened.position, input, static_cast<std::size_t>(size));
    opened.position = end;
    return size;
}

int FS_FPrintf(FileHandle_t file, const char* format, ...) {
    char line[ConsoleLineBytes];
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(line, sizeof(line), format, arguments);
    va_end(arguments);
    return FS_Write(line, static_cast<int>(std::strlen(line)), 1, file);
}

// As fseek: a place before the start is refused, one after the end is not.
void FS_Seek(FileHandle_t file, int position, FileSystemSeek_t start) {
    OpenedFile& opened = *Opened(file);
    long long place = position;
    if (start == FILESYSTEM_SEEK_CURRENT) {
        place += static_cast<long long>(opened.position);
    } else if (start == FILESYSTEM_SEEK_TAIL) {
        place += static_cast<long long>(stand_in::files[opened.name].size());
    }
    if (place >= 0) {
        opened.position = static_cast<std::size_t>(place);
    }
}

unsigned int FS_Tell(FileHandle_t file) {
    return static_cast<unsigned int>(Opened(file)->position);
}

void FS_Flush(FileHandle_t) {}

void FS_RemoveFile(const char* name, const char*) {
    stand_in::files.erase(name);
}

void FS_Rename(const char* from, const char* to) {
    const auto found = stand_in::files.find(from);
    if (found != stand_in::files.end()) {
        std::vector<std::uint8_t> bytes = std::move(found->second);
        stand_in::files.erase(found);
        stand_in::files[to] = std::move(bytes);
    }
}

const char* FS_GetLocalPath(const char* name, char* path, int size) {
    if (stand_in::files.find(name) == stand_in::files.end()) {
        return nullptr;
    }
    std::snprintf(path, static_cast<std::size_t>(size), "%s", name);
    return path;
}

// Memory.
void* Mem_Malloc(size_t size) {
    return std::malloc(size);
}

void* Mem_ZeroMalloc(size_t size) {
    return std::calloc(size, 1);
}

void Mem_Free(void* block) {
    std::free(block);
}

void Q_memset(void* destination, int value, int count) {
    std::memset(destination, value, static_cast<std::size_t>(count));
}

void Q_memcpy(void* destination, const void* source, int count) {
    std::memcpy(destination, source, static_cast<std::size_t>(count));
}

// Console and commands.
static void PrintLine(const char* format, va_list arguments) {
    char line[ConsoleLineBytes];
    std::vsnprintf(line, sizeof(line), format, arguments);
}

void Con_Printf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    PrintLine(format, arguments);
    va_end(arguments);
}

void Con_DPrintf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    PrintLine(format, arguments);
    va_end(arguments);
}

void COM_ExplainDisconnection(qboolean, const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    PrintLine(format, arguments);
    va_end(arguments);
}

int Cmd_Argc() {
    return static_cast<int>(stand_in::arguments.size());
}

const char* Cmd_Argv(int index) {
    const bool given = index >= 0 && index < Cmd_Argc();
    return given ? stand_in::arguments[static_cast<std::size_t>(index)].c_str() : "";
}

int COM_CheckParm(const char*) {
    return 0;
}

void Cvar_Set(const char*, const char*) {}

void Cbuf_AddText(const char* text) {
    UseText(text);
}

void Cbuf_AddTextToUntrustedBuffer(const char* text) {
    UseText(text);
}

// The filter for commands from outside belongs to the message tests.
qboolean ValidStuffText(const char* text) {
    UseText(text);
    return true;
}

// The client. It stops a playback and a recording before it forgets the server.
void CL_Disconnect() {
    if (cls.demoplayback) {
        CL_StopPlayback();
    } else if (cls.demorecording) {
        CL_Stop_f();
    }
    cls.state = ca_disconnected;
    cls.timedemo = false;
    cls.demoplayback = false;
    cls.signon = 0;
}

void CL_Disconnect_f() {
    CL_Disconnect();
}

void Host_EndGame(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    PrintLine(format, arguments);
    va_end(arguments);
    CL_Disconnect();
    throw stand_in::EndOfDemo();
}

int CL_GetFragmentSize(void*) {
    constexpr int FragmentBytes = 256;
    return FragmentBytes;
}

void Netchan_Setup(netsrc_t, netchan_t* channel, netadr_t, int, void*, int (*)(void*)) {
    *channel = netchan_t{};
}

void NET_ClearLagData(qboolean, qboolean) {}

int DispatchDirectUserMsg(const char*, int, void*) {
    return 1;
}

int V_ScreenFade(const char*, int, void* data) {
    Use(data, sizeof(ScreenFade));
    return 1;
}

void CL_HudMessage(const char*) {
    UseText(tm_demomessage.pMessage);
}

void hudWeaponAnim(int, int) {}

extern "C" void ClientDLL_ReadDemoBuffer(int size, byte* buffer) {
    Use(buffer, static_cast<std::size_t>(size));
}

void ClientDLL_DemoUpdateClientData(client_data_t* data) {
    Use(data, sizeof(*data));
}

sfx_t* CL_LookupSound(const char* name) {
    static sfx_t sound;
    if (std::strlen(name) >= sizeof(sound.name)) {
        return nullptr;
    }
    std::strcpy(sound.name, name);
    return &sound;
}

void S_StartStaticSound(int, int, sfx_t* sound, vec_t* origin, float, float, int, int) {
    UseText(sound->name);
    Use(origin, sizeof(vec3_t));
}

void S_StartDynamicSound(int, int, sfx_t* sound, vec_t* origin, float, float, int, int) {
    UseText(sound->name);
    Use(origin, sizeof(vec3_t));
}

unsigned int COM_GetApproxWavePlayLength(const char*) {
    return 0;
}

// The demo player module has its own target. Here it is not active.
qboolean DemoPlayer_IsActive() {
    return false;
}

void DemoPlayer_SetActive(int) {}
void DemoPlayer_ShowGUI() {}
void DemoPlayer_Stop() {}

int DemoPlayer_LoadGame(char*) {
    return 0;
}

int DemoPlayer_ReadDemoMessage(byte*, int) {
    return 0;
}

void DemoPlayer_GetDemoViewInfo(ref_params_t*, float*, int*) {}
void DemoPlayer_ReadNetchanState(int*, int*, int*, int*, int*, int*, int*) {}

void stand_in::Command(const std::vector<std::string>& words) {
    arguments = words;
    cmd_source = src_command;
}

void stand_in::Reset() {
    static model_t world;
    static char firstSentence[] = "first";
    static const bool filesStayInMemory = UseUserDataDirectory();
    if (!filesStayInMemory) {
        std::abort();
    }
    files.clear();
    arguments.clear();
    std::memset(&cl, 0, sizeof(cl));
    std::memset(static_cast<void*>(&cls), 0, sizeof(cls));
    std::memset(messageBuffer, 0, sizeof(messageBuffer));
    net_message = sizebuf_t{};
    net_message.data = messageBuffer;
    net_message.maxsize = sizeof(messageBuffer);
    realtime = 0.0;
    host_framecount = 0;
    std::strcpy(world.name, "maps/room.bsp");
    cl.worldmodel = &world;
    std::strcpy(com_gamedir, "cstrike");
    rgpszrawsentence[0] = firstSentence;
    cszrawsentences = 1;
}

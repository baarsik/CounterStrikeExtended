// Stand-ins for the socket, files and console around the network channel.
#include "download_name_folding.h"
#include "network.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

#if defined(_WIN32)
#define strcasecmp _stricmp
#endif

using stand_in::Read;
using stand_in::ReadText;

client_state_t cl;
client_static_t cls;
server_t sv;
modfuncs_t g_modfuncs;
cvar_t cl_allow_download = {"cl_allowdownload", "1", 0, 1.0f, nullptr};
cvar_t sv_lan = {"sv_lan", "0", 0, 0.0f, nullptr};
cvar_t sv_lan_rate = {"sv_lan_rate", "20000", 0, 20000.0f, nullptr};
cvar_t scr_downloading = {"scr_downloading", "-1", 0, -1.0f, nullptr};
extern cvar_t net_showpackets;
extern cvar_t sv_filetransfermaxsize;
double realtime;
qboolean g_bIsDedicatedServer;
netadr_t net_from;
netadr_t in_from;
sizebuf_t net_message;
int msg_readcount;
qboolean msg_badread;

namespace {
constexpr int FormattedTextBytes = 4096;

struct OpenedFile {
    std::string* bytes;
    std::size_t position;
};

std::map<std::string, std::string> files;
bool dedicated;

void ReadFormatted(const char* format, va_list arguments) {
    char text[FormattedTextBytes];
    std::vsnprintf(text, sizeof(text), format, arguments);
    ReadText(text);
}

FileHandle_t OpenBytes(std::string& bytes) {
    OpenedFile* file = static_cast<OpenedFile*>(Mem_Malloc(sizeof(OpenedFile)));
    *file = {&bytes, 0};
    return file;
}
}

#define CSE_READ_FORMATTED() \
    va_list arguments; \
    va_start(arguments, format); \
    ReadFormatted(format, arguments); \
    va_end(arguments)

// Neither side may be able to end the program of the other.
[[noreturn]] void Sys_Error(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    std::vfprintf(stderr, format, arguments);
    va_end(arguments);
    std::abort();
}

void Con_Printf(const char* format, ...) {
    CSE_READ_FORMATTED();
}

void Con_DPrintf(const char* format, ...) {
    CSE_READ_FORMATTED();
}

void Sys_Printf(char* format, ...) {
    CSE_READ_FORMATTED();
}

int CL_HasReservedHTTPDownload(const char* filename) {
    ReadText(filename);
    return false;
}

qboolean Host_IsServerActive() {
    return dedicated;
}

void Cbuf_AddText(const char* text) {
    ReadText(text);
}

void Cvar_RegisterVariable(cvar_t*) {}

char* NET_AdrToString(netadr_t) {
    static char address[] = "192.0.2.1:27005";
    return address;
}

void NET_SendPacket(netsrc_t, int size, void* data, netadr_t) {
    Read(data, static_cast<std::size_t>(size));
}

// The content of a packet is hidden with a fixed pattern. Without it a change of the input changes the same byte.
void COM_Munge2(byte*, int, int) {}
void COM_UnMunge2(byte*, int, int) {}

// Memory and text helpers of the engine do what the library does.
void Q_memcpy(void* destination, const void* source, int count) {
    if (count > 0) {
        std::memcpy(destination, source, static_cast<std::size_t>(count));
    }
}

int Q_memcmp(const void* first, const void* second, int count) {
    return std::memcmp(first, second, static_cast<std::size_t>(count));
}

int Q_strlen(const char* text) {
    return static_cast<int>(std::strlen(text));
}

char* Q_strstr(const char* text, const char* part) {
    return const_cast<char*>(std::strstr(text, part));
}

const char* Q_strrchr(const char* text, char character) {
    return std::strrchr(text, character);
}

int Q_strcmp(const char* first, const char* second) {
    return std::strcmp(first, second);
}

int Q_strncmp(const char* first, const char* second, int count) {
    return std::strncmp(first, second, static_cast<std::size_t>(count));
}

int Q_strcasecmp(const char* first, const char* second) {
    return strcasecmp(first, second);
}

// Files.
int FS_FileExists(const char* name) {
    return files.count(name) != 0;
}

FileHandle_t FS_Open(const char* name, const char* options) {
    if (options[0] == 'w') {
        files[name].clear();
        return OpenBytes(files[name]);
    }
    const auto found = files.find(name);
    return found == files.end() ? nullptr : OpenBytes(found->second);
}

// Only a download is written this way. Its name must stay below the download folder.
FileHandle_t FS_OpenPathID(const char* name, const char*, const char*) {
    if (std::strstr(name, "..") || std::strchr(name, ':') || name[0] == '/' || name[0] == '\\') {
        Sys_Error("A server can write outside of the download folder: %s", name);
    }
    return OpenBytes(files[name]);
}

void FS_Close(FileHandle_t handle) {
    Mem_Free(handle);
}

void FS_Seek(FileHandle_t handle, int position, FileSystemSeek_t) {
    static_cast<OpenedFile*>(handle)->position = static_cast<std::size_t>(position);
}

unsigned int FS_Size(FileHandle_t handle) {
    return static_cast<unsigned int>(static_cast<OpenedFile*>(handle)->bytes->size());
}

int32 FS_GetFileTime(const char* name) {
    return files.count(name) != 0;
}

int FS_Read(void* output, int size, int, FileHandle_t handle) {
    OpenedFile& file = *static_cast<OpenedFile*>(handle);
    if (file.position >= file.bytes->size()) {
        return 0;
    }
    const std::size_t count = std::min(static_cast<std::size_t>(size), file.bytes->size() - file.position);
    std::memcpy(output, file.bytes->data() + file.position, count);
    file.position += count;
    return static_cast<int>(count);
}

int FS_Write(const void* input, int size, int, FileHandle_t handle) {
    static_cast<OpenedFile*>(handle)->bytes->append(static_cast<const char*>(input), static_cast<std::size_t>(size));
    return size;
}

void FS_RemoveFile(const char* name, const char*) {
    files.erase(name);
}

void FS_CreateDirHierarchy(const char* path, const char*) {
    ReadText(path);
}

#include "network_functions.inc"

namespace stand_in {
void ResetNetwork(bool serverReceives) {
    files.clear();
    dedicated = serverReceives;
    g_bIsDedicatedServer = serverReceives;
    sv.active = serverReceives;
    realtime = 100.0;
    sv_filetransfermaxsize.value = 10485760.0f;
    net_message = {};
    msg_readcount = 0;
    msg_badread = FALSE;
    std::memset(&gNetSplit, 0, sizeof(gNetSplit));
    std::fill(std::begin(gNetSplitFlags), std::end(gNetSplitFlags), -1);
    gNetSplitFrom = {};
}

bool ReceiveDatagram(const unsigned char* data, std::size_t size, const netadr_t& from) {
    // The game has a buffer of a fixed size and reads the first number of a packet that is shorter.
    static byte buffer[MAX_NETWORK_MESSAGE_BYTES];
    const std::size_t length = std::min<std::size_t>(size, MAX_RECEIVE_PACKET_BYTES - 1);
    std::memset(buffer, 0, sizeof(int));
    if (length > 0) {
        std::memcpy(buffer, data, length);
    }
    net_message.buffername = "net_message";
    net_message.data = buffer;
    net_message.maxsize = sizeof(buffer);
    net_message.cursize = static_cast<int>(length);
    net_message.flags = 0;
    in_from = from;
    net_from = from;
    if (length < sizeof(SPLITPACKET) || reinterpret_cast<SPLITPACKET*>(buffer)->netID != SPLIT_PACKET_ID) {
        return length > 0;
    }
    return NET_GetLong(reinterpret_cast<char*>(buffer), static_cast<int>(length), &net_message.cursize) != FALSE;
}

void AddFile(const char* name, const std::string& content) {
    files[name] = content;
}

void RemoveFiles() {
    files.clear();
}
}

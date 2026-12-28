#include "engine_bindings.h"

#include "client.h"
#include "cmd.h"
#include "conprint.h"
#include "cvar.h"
#include "engine_apiproxy.h"
#include "filesystem.h"
#include "host.h"
#include "mem.h"
#include "server.h"
#include "sys.h"

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>

client_state_t cl;
client_static_t cls;
server_t sv;
cvar_t cl_allow_download = {"cl_allow_download", "1", 0, 1.0f, nullptr};
cvar_t sv_lan = {"sv_lan", "0", 0, 0.0f, nullptr};
cvar_t sv_lan_rate = {"sv_lan_rate", "20000", 0, 20000.0f, nullptr};
cvar_t scr_downloading = {"scr_downloading", "-1", 0, -1.0f, nullptr};
modfuncs_t g_modfuncs;
double realtime = 1.0;
qboolean g_bIsDedicatedServer = FALSE;
netadr_t net_from;
sizebuf_t net_message;
int msg_readcount;
qboolean msg_badread;

std::map<std::string, FixtureFile> gameFiles;
std::map<std::string, std::string> downloadedFiles;
std::set<std::string> reservedFiles;
std::vector<std::string> sentPackets;
std::string consoleText;
bool storeWrites = true;
int shortWriteBytes = 0;
std::size_t liveAllocations = 0;
int openFiles = 0;
int filesWritten = 0;

namespace {

constexpr int MessageBytes = 65536;
byte messageBuffer[MessageBytes];

struct OpenedFile {
    std::string* bytes;
    std::size_t position;
    bool directory;
    bool download;
};

void Print(const char* format, va_list arguments) {
    char text[4096];
    std::vsnprintf(text, sizeof(text), format, arguments);
    consoleText += text;
}

FileHandle_t OpenBytes(std::string* bytes, bool directory, bool download) {
    ++openFiles;
    return new OpenedFile{bytes, 0, directory, download};
}

} // namespace

void ReceivePacket(const std::string& packet, const netadr_t& from) {
    net_message.data = messageBuffer;
    net_message.maxsize = sizeof(messageBuffer);
    net_message.buffername = "net_message";
    net_message.flags = 0;
    std::memcpy(messageBuffer, packet.data(), packet.size());
    net_message.cursize = static_cast<int>(packet.size());
    net_from = from;
}

void Con_Printf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    Print(format, arguments);
    va_end(arguments);
}

void Con_DPrintf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    Print(format, arguments);
    va_end(arguments);
}

void Sys_Printf(char*, ...) {
}

void* Mem_Malloc(size_t size) {
    ++liveAllocations;
    return std::malloc(size ? size : 1);
}

void* Mem_ZeroMalloc(size_t size) {
    ++liveAllocations;
    return std::calloc(1, size ? size : 1);
}

void Mem_Free(void* block) {
    if (block) {
        --liveAllocations;
    }
    std::free(block);
}

void Q_memcpy(void* destination, const void* source, int count) {
    if (count > 0) {
        std::memcpy(destination, source, static_cast<std::size_t>(count));
    }
}

void Q_memset(void* destination, int fill, int count) {
    if (count > 0) {
        std::memset(destination, fill, static_cast<std::size_t>(count));
    }
}

int Q_strlen(const char* text) {
    return static_cast<int>(std::strlen(text));
}

char* Q_strstr(const char* text, const char* substring) {
    return const_cast<char*>(std::strstr(text, substring));
}

int Q_strncmp(const char* first, const char* second, int count) {
    return std::strncmp(first, second, static_cast<std::size_t>(count));
}

void Q_strncpy(char* destination, const char* source, int count) {
    std::strncpy(destination, source, static_cast<std::size_t>(count));
}

void Q_strncpy_s(char* destination, const char* source, int count) {
    std::snprintf(destination, static_cast<std::size_t>(count), "%s", source);
}

void COM_FixSlashes(char*) {
}

void COM_Munge2(byte*, int, int) {
}

void COM_UnMunge2(byte*, int, int) {
}

void Cbuf_AddText(const char* text) {
    consoleText += text;
}

void Cvar_RegisterVariable(cvar_t*) {
}

int CL_HasReservedHTTPDownload(const char* filename) {
    return reservedFiles.count(filename) != 0;
}

qboolean Host_IsServerActive() {
    return FALSE;
}

qboolean IsSafeFileToDownload(const char*) {
    return TRUE;
}

char* NET_AdrToString(netadr_t) {
    static char text[] = "peer";
    return text;
}

qboolean NET_CompareAdr(netadr_t first, netadr_t second) {
    return first.type == second.type && first.port == second.port;
}

void NET_SendPacket(netsrc_t, int length, void* data, netadr_t) {
    sentPackets.emplace_back(static_cast<const char*>(data), static_cast<std::size_t>(length));
}

qboolean SZ_HasSpace(sizebuf_t* buffer, int length) {
    return buffer->cursize + length <= buffer->maxsize;
}

void SZ_Clear(sizebuf_t* buffer) {
    buffer->cursize = 0;
    buffer->flags &= ~FSB_OVERFLOWED;
}

void* SZ_GetSpace(sizebuf_t* buffer, int length) {
    if (length < 0 || !SZ_HasSpace(buffer, length)) {
        std::fprintf(stderr, "message buffer %s cannot take %d bytes\n", buffer->buffername, length);
        std::abort();
    }
    void* output = buffer->data + buffer->cursize;
    buffer->cursize += length;
    return output;
}

void SZ_Write(sizebuf_t* buffer, const void* data, int length) {
    Q_memcpy(SZ_GetSpace(buffer, length), data, length);
}

void MSG_WriteByte(sizebuf_t* buffer, int value) {
    const byte data = static_cast<byte>(value);
    SZ_Write(buffer, &data, sizeof(data));
}

void MSG_WriteShort(sizebuf_t* buffer, int value) {
    MSG_WriteByte(buffer, value);
    MSG_WriteByte(buffer, value >> 8);
}

void MSG_WriteLong(sizebuf_t* buffer, int value) {
    MSG_WriteShort(buffer, value);
    MSG_WriteShort(buffer, value >> 16);
}

void MSG_WriteString(sizebuf_t* buffer, const char* text) {
    SZ_Write(buffer, text, Q_strlen(text) + 1);
}

void MSG_WriteBuf(sizebuf_t* buffer, int size, const void* data) {
    SZ_Write(buffer, data, size);
}

void MSG_BeginReading() {
    msg_readcount = 0;
    msg_badread = FALSE;
}

int MSG_ReadByte() {
    if (msg_readcount >= net_message.cursize) {
        msg_badread = TRUE;
        return -1;
    }
    return net_message.data[msg_readcount++];
}

int MSG_ReadShort() {
    const int low = MSG_ReadByte();
    const int high = MSG_ReadByte();
    return msg_badread ? -1 : static_cast<short>(low | (high << 8));
}

int MSG_ReadLong() {
    const unsigned int low = static_cast<unsigned short>(MSG_ReadShort());
    const unsigned int high = static_cast<unsigned short>(MSG_ReadShort());
    return msg_badread ? -1 : static_cast<int>(low | (high << 16));
}

char* MSG_ReadString() {
    static char text[8192];
    std::size_t length = 0;
    for (int character = MSG_ReadByte(); character > 0 && length < sizeof(text) - 1; character = MSG_ReadByte()) {
        text[length++] = static_cast<char>(character);
    }
    text[length] = '\0';
    return text;
}

int FS_FileExists(const char* name) {
    return downloadedFiles.count(name) != 0;
}

FileHandle_t FS_Open(const char* name, const char* options) {
    if (options[0] == 'w') {
        if (!storeWrites) {
            return nullptr;
        }
        FixtureFile& file = gameFiles[name];
        file = FixtureFile{};
        file.time = 1000;
        ++filesWritten;
        return OpenBytes(&file.bytes, false, false);
    }
    const auto found = gameFiles.find(name);
    return found == gameFiles.end() ? nullptr : OpenBytes(&found->second.bytes, found->second.directory, false);
}

FileHandle_t FS_OpenPathID(const char* name, const char*, const char*) {
    return OpenBytes(&downloadedFiles[name], false, true);
}

void FS_Close(FileHandle_t handle) {
    --openFiles;
    delete static_cast<OpenedFile*>(handle);
}

void FS_Seek(FileHandle_t handle, int position, FileSystemSeek_t) {
    static_cast<OpenedFile*>(handle)->position = static_cast<std::size_t>(position);
}

unsigned int FS_Size(FileHandle_t handle) {
    return static_cast<unsigned int>(static_cast<OpenedFile*>(handle)->bytes->size());
}

int FS_GetFileTime(const char* name) {
    const auto found = gameFiles.find(name);
    return found == gameFiles.end() ? 0 : found->second.time;
}

int FS_Read(void* output, int size, int, FileHandle_t handle) {
    OpenedFile& file = *static_cast<OpenedFile*>(handle);
    if (file.directory || file.position >= file.bytes->size()) {
        return 0;
    }
    const std::size_t count = std::min(static_cast<std::size_t>(size), file.bytes->size() - file.position);
    std::memcpy(output, file.bytes->data() + file.position, count);
    file.position += count;
    return static_cast<int>(count);
}

int FS_Write(const void* input, int size, int, FileHandle_t handle) {
    OpenedFile& file = *static_cast<OpenedFile*>(handle);
    const int stored = file.download ? size : size - shortWriteBytes;
    file.bytes->append(static_cast<const char*>(input), static_cast<std::size_t>(stored));
    return stored;
}

void FS_RemoveFile(const char* name, const char*) {
    gameFiles.erase(name);
}

void FS_CreateDirHierarchy(const char*, const char*) {
}

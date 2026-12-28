#include "engine_bindings.h"

#include "client.h"
#include "common.h"
#include "conprint.h"
#include "cvar.h"
#include "mem.h"

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>

client_static_t cls;
cvar_t rate = {"rate", "30000", 0, 30000.0f, nullptr};
double realtime = 0.0;
double g_flLatency = 0.0;
netadr_t net_local_adr;
netadr_t net_from;
sizebuf_t net_message;
int msg_readcount;
const char com_empty_string[] = "";
int packetsSent = 0;

namespace {

std::map<void*, std::size_t> liveBlocks;
bool reuseFreedBlocks = false;
void* freedBlock = nullptr;
std::size_t freedBytes = 0;

short SwapShort(short value) {
    const unsigned int bits = static_cast<unsigned short>(value);
    return static_cast<short>((bits >> 8) | (bits << 8));
}

} // namespace

short (*BigShort)(short value) = SwapShort;

std::size_t LiveAllocations() {
    return liveBlocks.size();
}

void ReuseFreedBlocks(bool reuse) {
    reuseFreedBlocks = reuse;
    std::free(freedBlock);
    freedBlock = nullptr;
}

void* Mem_ZeroMalloc(size_t size) {
    void* block = nullptr;
    if (freedBlock && freedBytes == size) {
        block = freedBlock;
        freedBlock = nullptr;
        std::memset(block, 0, size);
    } else {
        block = std::calloc(1, size);
    }
    liveBlocks[block] = size;
    return block;
}

void Mem_Free(void* block) {
    if (!block) {
        return;
    }
    const auto found = liveBlocks.find(block);
    if (found == liveBlocks.end()) {
        std::fprintf(stderr, "a block is freed twice\n");
        std::exit(1);
    }
    const std::size_t bytes = found->second;
    liveBlocks.erase(found);
    if (reuseFreedBlocks) {
        std::free(freedBlock);
        freedBlock = block;
        freedBytes = bytes;
        return;
    }
    std::free(block);
}

void Con_Printf(const char* format, ...) {
    va_list arguments;
    va_start(arguments, format);
    std::vfprintf(stderr, format, arguments);
    va_end(arguments);
}

char* va(const char* format, ...) {
    constexpr int BufferCount = 16;
    constexpr int BufferBytes = 1024;
    static char buffers[BufferCount][BufferBytes];
    static int current;
    current = (current + 1) % BufferCount;
    va_list arguments;
    va_start(arguments, format);
    std::vsnprintf(buffers[current], BufferBytes, format, arguments);
    va_end(arguments);
    return buffers[current];
}

void Q_memset(void* destination, int value, int count) {
    std::memset(destination, value, static_cast<std::size_t>(count));
}

int Q_strlen(const char* text) {
    return static_cast<int>(std::strlen(text));
}

int Q_strcmp(const char* first, const char* second) {
    return std::strcmp(first, second);
}

int Q_strncmp(const char* first, const char* second, int count) {
    return std::strncmp(first, second, static_cast<std::size_t>(count));
}

int Q_strcasecmp(const char* first, const char* second) {
#if defined(_WIN32)
    return _stricmp(first, second);
#else
    return strcasecmp(first, second);
#endif
}

void Q_strncpy(char* destination, const char* source, int count) {
    std::strncpy(destination, source, static_cast<std::size_t>(count));
}

char* Q_strstr(const char* text, const char* substring) {
    return const_cast<char*>(std::strstr(text, substring));
}

void NET_Config(qboolean) {
}

char* NET_AdrToString(netadr_t address) {
    return va("%i.%i.%i.%i:%i", address.ip[0], address.ip[1], address.ip[2], address.ip[3], address.port);
}

qboolean NET_StringToAdr(char* text, netadr_t* address) {
    int ip[4];
    int port = 0;
    if (std::sscanf(text, "%d.%d.%d.%d:%d", &ip[0], &ip[1], &ip[2], &ip[3], &port) != 5) {
        return FALSE;
    }
    *address = netadr_t{};
    address->type = NA_IP;
    for (int index = 0; index < 4; ++index) {
        address->ip[index] = static_cast<unsigned char>(ip[index]);
    }
    address->port = static_cast<unsigned short>(port);
    return TRUE;
}

qboolean NET_CompareAdr(netadr_t first, netadr_t second) {
    return first.type == second.type && std::memcmp(first.ip, second.ip, sizeof(first.ip)) == 0
        && first.port == second.port;
}

void NET_SendPacket(netsrc_t, int, void*, netadr_t) {
    ++packetsSent;
}

void MSG_WriteByte(sizebuf_t* buffer, int value) {
    if (buffer->cursize >= buffer->maxsize) {
        std::fprintf(stderr, "a message does not fit\n");
        std::exit(1);
    }
    buffer->data[buffer->cursize++] = static_cast<byte>(value);
}

void MSG_WriteLong(sizebuf_t* buffer, int value) {
    for (int shift = 0; shift < 32; shift += 8) {
        MSG_WriteByte(buffer, value >> shift);
    }
}

void MSG_WriteString(sizebuf_t* buffer, const char* text) {
    do {
        MSG_WriteByte(buffer, *text);
    } while (*text++);
}

void MSG_BeginReading() {
    msg_readcount = 0;
}

int MSG_ReadByte() {
    return msg_readcount < net_message.cursize ? net_message.data[msg_readcount++] : -1;
}

int MSG_ReadShort() {
    const int low = MSG_ReadByte() & 0xff;
    const int high = MSG_ReadByte() & 0xff;
    return static_cast<short>(low | (high << 8));
}

int MSG_ReadLong() {
    const unsigned int low = static_cast<unsigned short>(MSG_ReadShort());
    const unsigned int high = static_cast<unsigned short>(MSG_ReadShort());
    return static_cast<int>(low | (high << 16));
}

float MSG_ReadFloat() {
    const int bits = MSG_ReadLong();
    float value;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

char* MSG_ReadString() {
    static char text[2048];
    std::size_t length = 0;
    for (int character = MSG_ReadByte(); character > 0 && length < sizeof(text) - 1; character = MSG_ReadByte()) {
        text[length++] = static_cast<char>(character);
    }
    text[length] = '\0';
    return text;
}

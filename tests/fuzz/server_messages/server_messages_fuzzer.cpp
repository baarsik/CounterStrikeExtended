// Handles packets of two players as the server does, and answers them as it does once per frame.
//
// The first byte holds the start options below. After it come up to 32 steps. Each has a byte that says what arrives,
// a length of two bytes and the content.
#include "../client_messages/delta_table.h"
#include "server_state.h"

#include <algorithm>
#include <cstring>

extern int net_drop;

void DELTA_Init();

void SV_ExecuteClientMessage(client_t* client);
void SV_ProcessFile(client_t* client, char* filename);
void SV_SendClientMessages();
qboolean SV_RequestMissingResources();

namespace {
// Start options.
constexpr unsigned FirstOnlyConnected = 1; // The first player has not entered the game yet.
constexpr unsigned SinglePlayer = 2;
constexpr unsigned Cheats = 4;
constexpr unsigned Frozen = 8;
constexpr unsigned Relay = 16;
constexpr unsigned Host = 32; // The first player runs the server and may kick others.

// What arrives.
constexpr unsigned SecondPlayer = 1;
constexpr unsigned UploadedFile = 2;
constexpr unsigned NoFrame = 4; // Another packet follows in the same frame.
constexpr unsigned LostPacketShift = 3;

constexpr int MaximumSteps = 32;
constexpr int Players = 4;
constexpr double FrameSeconds = 0.02;
constexpr std::size_t StepHeaderBytes = 3;
// The bit reader copies whole words. The game has a buffer of a fixed size that is larger than its messages.
constexpr std::size_t ReadAheadBytes = 32;

void ReceivePacket(client_t* client, const byte* data, std::size_t size, int lost) {
    net_message = {};
    net_message.buffername = "net_message";
    net_message.data = static_cast<byte*>(Mem_ZeroMalloc(size + ReadAheadBytes));
    if (size > 0) {
        std::memcpy(net_message.data, data, size);
    }
    net_message.maxsize = static_cast<int>(size + ReadAheadBytes);
    net_message.cursize = static_cast<int>(size);
    client->netchan.incoming_sequence += 1 + lost;
    client->netchan.incoming_acknowledged = client->netchan.outgoing_sequence - 1;
    client->netchan.last_received = static_cast<float>(realtime);
    net_drop = lost;
    MSG_BeginReading();
    client->send_message = TRUE;
    SV_ExecuteClientMessage(client);
    Mem_Free(net_message.data);
    net_message.data = nullptr;
}

// The name of the file ends with a zero. The rest is its content.
void ReceiveFile(client_t* client, const byte* data, std::size_t size) {
    netchan_t& channel = client->netchan;
    const std::size_t nameBytes = std::min(size, sizeof(channel.incomingfilename) - 1);
    std::memcpy(channel.incomingfilename, data, nameBytes);
    channel.incomingfilename[nameBytes] = '\0';
    const std::size_t used = std::min(size, std::strlen(channel.incomingfilename) + 1);
    byte* content = static_cast<byte*>(Mem_Malloc(size - used + 1));
    std::memcpy(content, data + used, size - used);
    channel.tempbuffer = content;
    channel.tempbuffersize = static_cast<int>(size - used);
    host_client = client;
    SV_ProcessFile(client, channel.incomingfilename);
    Mem_Free(content);
    channel.tempbuffer = nullptr;
    channel.tempbuffersize = 0;
}

void RunFrame() {
    for (int index = 0; index < svs.maxclients; ++index) {
        host_client = &svs.clients[index];
        if (host_client->active || host_client->spawned || host_client->connected) {
            SV_RequestMissingResources();
        }
    }
    SV_SendClientMessages();
    realtime += FrameSeconds;
    host_frametime = FrameSeconds;
    sv.time += FrameSeconds;
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const bool prepared = [] {
        COM_Init(nullptr);
        DELTA_Init();
        stand_in::PrepareOnce(DeltaTable);
        stand_in::ForgetMemory();
        return true;
    }();
    if (!prepared || size == 0) {
        return 0;
    }
    const unsigned options = data[0];
    ++data;
    --size;
    stand_in::ResetTimes();
    stand_in::StartMap((options & SinglePlayer) ? 1 : Players, (options & Cheats) != 0);
    if (options & FirstOnlyConnected) {
        stand_in::ConnectPlayer(0);
    } else {
        stand_in::SpawnPlayer(0);
        svs.clients[0].edict->v.flags |= (options & Frozen) ? FL_FROZEN : 0;
        svs.clients[0].proxy = (options & Relay) != 0;
    }
    if (options & Host) {
        svs.clients[0].netchan.remote_address.type = NA_LOOPBACK;
    }
    if (!(options & SinglePlayer)) {
        stand_in::SpawnPlayer(1);
    }
    for (int step = 0; step < MaximumSteps && size >= StepHeaderBytes; ++step) {
        const unsigned kind = data[0];
        const std::size_t length = data[1] | static_cast<std::size_t>(data[2]) << 8;
        data += StepHeaderBytes;
        size -= StepHeaderBytes;
        const std::size_t received = std::min(length, size);
        client_t* client = &svs.clients[(kind & SecondPlayer) && svs.maxclients > 1 ? 1 : 0];
        // The server only looks for the address of players who are still there.
        if (client->connected || client->active || client->spawned) {
            if (kind & UploadedFile) {
                ReceiveFile(client, data, received);
            } else {
                ReceivePacket(client, data, received, static_cast<int>(kind >> LostPacketShift));
            }
        }
        data += received;
        size -= received;
        if (!(kind & NoFrame)) {
            RunFrame();
        }
    }
    // The command parser keeps the words of the last command.
    Cmd_TokenizeString("");
    stand_in::FreeMemory();
    return 0;
}

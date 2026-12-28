// Receives packets of a server or a player, puts their fragments together and answers them.
//
// The first byte holds the options below. After it come up to 64 steps. Each has a byte that says what happens, a
// length of two bytes and the content.
#include "network.h"

#include <algorithm>
#include <cstdint>
#include <cstring>

extern char gDownloadFile[DOWNLOAD_FILENAME_BYTES];

extern cvar_t sv_filetransfercompression;

namespace {
// Options.
constexpr unsigned ServerReceives = 1;
constexpr unsigned SmallFragments = 2;
constexpr unsigned FileExists = 4;
constexpr unsigned CompressFiles = 8;

// What happens. The lower two bits choose, the others belong to the packet.
constexpr unsigned KindMask = 3;
constexpr unsigned Datagram = 0;      // The content is everything that the socket gets.
constexpr unsigned NextPacket = 1;    // The content follows the sequence numbers that the channel expects.
constexpr unsigned SendFile = 2;      // The content is the name of a file that the other side asked for.
constexpr unsigned SendMessage = 3;   // The content is a message that does not fit into one packet.
constexpr unsigned ReliableBit = 4;
constexpr unsigned FragmentBit = 8;
constexpr unsigned Acknowledged = 16;
constexpr unsigned OtherSender = 32;
constexpr unsigned SmallMessage = 4;  // The message goes out with the next packet.
constexpr unsigned FilesVanish = 4;   // The files are gone after the request.

constexpr std::uint32_t ReliableFlag = 1u << 31;
constexpr std::uint32_t FragmentFlag = 1u << 30;
constexpr int MaximumSteps = 64;
constexpr std::size_t StepHeaderBytes = 3;
constexpr double PacketSeconds = 0.05;

netchan_t serverChannel;

int BlockSize(void* small) {
    constexpr int SmallBytes = 16;
    constexpr int NormalBytes = 1024;
    return small ? SmallBytes : NormalBytes;
}

netadr_t Address(unsigned char host) {
    netadr_t address = {};
    address.type = NA_IP;
    address.ip[3] = host;
    address.port = 27015;
    return address;
}

qboolean HasGoldSourceNetwork(netchan_t*, sizebuf_t*) {
    return TRUE;
}

// The message handlers have a target of their own.
void ReadMessage() {
    if (net_message.cursize > msg_readcount) {
        stand_in::Read(net_message.data + msg_readcount, static_cast<std::size_t>(net_message.cursize - msg_readcount));
    }
}

void Process(netchan_t* channel) {
    constexpr int SmallestPacketBytes = 8;
    int first;
    std::memcpy(&first, net_message.data, sizeof(first));
    const bool client = channel == &cls.netchan;
    if (first == -1 || (client && net_message.cursize < SmallestPacketBytes)) {
        return;
    }
    if (Netchan_Process(channel)) {
        ReadMessage();
    }
    if (client) {
        Netchan_UpdateProgress(channel);
        stand_in::ReadText(gDownloadFile);
    }
    if (!Netchan_IncomingReady(channel)) {
        return;
    }
    if (Netchan_CopyNormalFragments(channel)) {
        MSG_BeginReading();
        ReadMessage();
    }
    if (Netchan_CopyFileFragments(channel)) {
        stand_in::ReadText(channel->incomingfilename);
        if (channel->incomingfilename[0] == '!') {
            stand_in::Read(channel->tempbuffer, static_cast<std::size_t>(channel->tempbuffersize));
        }
    }
}

void ReceiveNext(netchan_t* channel, unsigned kind, const unsigned char* content, std::size_t size) {
    std::uint32_t header[2] = {static_cast<std::uint32_t>(channel->incoming_sequence) + 1,
        static_cast<std::uint32_t>(channel->outgoing_sequence) - 1};
    header[0] |= (kind & ReliableBit) ? ReliableFlag : 0;
    header[0] |= (kind & FragmentBit) ? FragmentFlag : 0;
    const bool acknowledged = (kind & Acknowledged) != 0;
    header[1] |= (channel->reliable_sequence != 0) == acknowledged ? ReliableFlag : 0;
    std::string packet(reinterpret_cast<const char*>(header), sizeof(header));
    packet.append(reinterpret_cast<const char*>(content), size);
    const netadr_t from = (kind & OtherSender) ? Address(9) : channel->remote_address;
    if (stand_in::ReceiveDatagram(reinterpret_cast<const unsigned char*>(packet.data()), packet.size(), from)) {
        Process(channel);
    }
}

void Queue(netchan_t* channel, unsigned kind, const unsigned char* content, std::size_t size) {
    std::string bytes(reinterpret_cast<const char*>(content), size);
    if ((kind & KindMask) == SendMessage) {
        if (kind & SmallMessage) {
            SZ_Write(&channel->message, bytes.data(), static_cast<int>(bytes.size()));
            return;
        }
        sizebuf_t message = {};
        message.buffername = "message";
        message.data = reinterpret_cast<byte*>(&bytes[0]);
        message.maxsize = static_cast<int>(bytes.size());
        message.cursize = message.maxsize;
        Netchan_CreateFragments(channel != &cls.netchan, channel, &message);
    } else {
        const std::string name = bytes.substr(0, bytes.find('\0'));
        std::string buffer = name.substr(0, MAX_PATH - 1);
        if (buffer.empty()) {
            return;
        }
        if (buffer[0] == '!') {
            Netchan_CreateFileFragmentsFromBuffer(TRUE, channel, &buffer[0], reinterpret_cast<byte*>(&bytes[0]),
                static_cast<int>(bytes.size()));
        } else {
            Netchan_CreateFileFragments(TRUE, channel, &buffer[0]);
        }
    }
    Netchan_FragSend(channel);
    if ((kind & KindMask) == SendFile && (kind & FilesVanish)) {
        stand_in::RemoveFiles();
    }
}

void Run(const std::uint8_t* data, std::size_t size) {
    const unsigned options = data[0];
    ++data;
    --size;
    const bool serverReceives = (options & ServerReceives) != 0;
    std::memset(&cls, 0, sizeof(cls));
    std::memset(&serverChannel, 0, sizeof(serverChannel));
    gDownloadFile[0] = '\0';
    stand_in::ResetNetwork(serverReceives);
    sv_filetransfercompression.value = (options & CompressFiles) ? 1.0f : 0.0f;
    stand_in::AddFile("maps/test.bsp", std::string(3000, 'm') + "end");
    stand_in::AddFile("empty.txt", "");
    if (options & FileExists) {
        stand_in::AddFile("sound/new.wav", "x");
    }
    cls.state = ca_active;
    netchan_t* channel = serverReceives ? &serverChannel : &cls.netchan;
    static char small;
    Netchan_Setup(serverReceives ? NS_SERVER : NS_CLIENT, channel, Address(1), 0,
        (options & SmallFragments) ? &small : nullptr, BlockSize);
    for (int step = 0; step < MaximumSteps && size >= StepHeaderBytes; ++step) {
        const unsigned kind = data[0];
        const std::size_t length = data[1] | static_cast<std::size_t>(data[2]) << 8;
        data += StepHeaderBytes;
        size -= StepHeaderBytes;
        const std::size_t used = std::min(length, size);
        switch (kind & KindMask) {
        case Datagram:
            if (stand_in::ReceiveDatagram(data, used, Address((kind & OtherSender) ? 9 : 1))) {
                Process(channel);
            }
            break;
        case NextPacket:
            ReceiveNext(channel, kind, data, used);
            break;
        default:
            Queue(channel, kind, data, used);
            break;
        }
        data += used;
        size -= used;
        // The channel overflows if the other side sends a fragment that is too long. The server then drops the player.
        if (channel->message.flags & FSB_OVERFLOWED) {
            break;
        }
        realtime += PacketSeconds;
        byte command = clc_nop;
        Netchan_Transmit(channel, sizeof(command), &command);
    }
    Netchan_Clear(channel);
}
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    g_modfuncs.m_pfnProcessIncomingNet = HasGoldSourceNetwork;
    Run(data, size);
    stand_in::RequireNoMemory();
    return 0;
}

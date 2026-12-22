#include "fakes.h"

#include "HLTV/common/NetChannel.h"

#include <bzlib.h>

namespace {

constexpr unsigned int ReliableFlag = 1u << 31;
constexpr unsigned int FragmentFlag = 1u << 30;
constexpr int NormalStream = 0;
constexpr int FileStream = 1;

struct Fragment {
    bool present = false;
    unsigned int id = 0;
    int offset = 0;
    int length = 0;
};

unsigned int FragmentId(unsigned int number, unsigned int count) {
    return (number << 16) | count;
}

// Records what a channel sends; the test hands it to the peer.
struct Peer {
    FakeSystem* system;
    FakeSocket socketObject;
    NetChannel channel;

    explicit Peer(FakeSystem* host) : system(host) {
        NetAddress target = MakeAddress(9);
        Require(channel.Create(system, &socketObject, &target), "channel is created");
        channel.SetConnected(true);
    }
    ~Peer() {
        channel.Close();
    }

    // Sends one crafted packet with valid framing and munging to this channel.
    void Receive(unsigned int sequence, const Fragment (&fragments)[2], const Bytes& payload,
        bool fragmented = true) {
        BitBuffer packet(8192);
        packet.WriteLong(sequence | (fragmented ? FragmentFlag | ReliableFlag : 0));
        packet.WriteLong(0);
        if (fragmented) {
            for (const Fragment& fragment : fragments) {
                packet.WriteByte(fragment.present ? 1 : 0);
                if (fragment.present) {
                    packet.WriteLong(fragment.id);
                    packet.WriteShort(fragment.offset);
                    packet.WriteShort(fragment.length);
                }
            }
        }
        if (!payload.empty()) {
            packet.WriteBuf(payload.data(), static_cast<int>(payload.size()));
        }
        const int size = packet.CurrentSize();
        COM_Munge2(packet.data + 8, size - 8, static_cast<unsigned char>(sequence));
        // An exact allocation exposes any access past the datagram.
        Bytes exact(packet.data, packet.data + size);
        channel.ProcessIncoming(exact.data(), size);
    }

    int Packets() {
        return channel.incomingPackets.CountElements();
    }
};

Bytes RandomBytes(std::size_t size) {
    std::minstd_rand generator(7);
    Bytes result(size);
    for (unsigned char& value : result) {
        value = static_cast<unsigned char>(generator() >> 8);
    }
    return result;
}

// Moves datagrams both ways until the sender has nothing left.
void Exchange(FakeSystem& system, Peer& sender, Peer& receiver, int rounds) {
    for (int round = 0; round < rounds; ++round) {
        for (Peer* from : {&sender, &receiver}) {
            Peer* to = from == &sender ? &receiver : &sender;
            system.time += 1.0;
            from->channel.TransmitOutgoing();
            for (SentPacket& packet : from->socketObject.sent) {
                to->channel.ProcessIncoming(packet.bytes.data(), static_cast<int>(packet.bytes.size()));
            }
            from->socketObject.sent.clear();
        }
    }
}

Bytes Collect(Peer& peer, std::size_t expected) {
    Bytes result;
    while (NetPacket* packet = peer.channel.GetPacket()) {
        if (static_cast<std::size_t>(packet->data.maxSize) == expected) {
            result.assign(packet->data.data, packet->data.data + packet->data.maxSize);
        }
        peer.channel.FreePacket(packet);
    }
    return result;
}

void RoundTrip() {
    FakeSystem system;
    for (const std::size_t size : {std::size_t{100}, std::size_t{256}, std::size_t{5000}, std::size_t{60000}}) {
        for (const bool compressible : {false, true}) {
            Peer sender(&system);
            Peer receiver(&system);
            Bytes message = RandomBytes(size);
            if (compressible) {
                std::fill(message.begin(), message.end(), static_cast<unsigned char>(size % 200));
            }
            const Bytes expected = message;
            Require(sender.channel.CreateFragmentsFromBuffer(message.data(), static_cast<int>(size), NormalStream,
                nullptr), "message is queued");
            Exchange(system, sender, receiver, static_cast<int>(size / 256) + 4);
            Require(Collect(receiver, size) == expected, "a fragmented message arrives unchanged");
            Require(!receiver.channel.IsCrashed(), "a valid message keeps the channel healthy");
        }
    }
}

// The file stream a client receives is the file name followed by the raw or compressed data.
void CheckFileStream(const Bytes& data, const std::string& name) {
    FakeSystem system;
    Peer sender(&system);
    Bytes source = data;
    std::string fileName = name;
    Require(sender.channel.CreateFragmentsFromBuffer(source.data(), static_cast<int>(source.size()), FileStream,
        &fileName[0]), "file is queued");
    Require(source == data, "queueing a file leaves the shared resource unchanged");

    Bytes stream;
    int fragments = 0;
    for (NetChannel::fragbuf_t* part = sender.channel.waitlist[FileStream]->fragbufs; part; part = part->next) {
        ++fragments;
        Require(part->bufferId == fragments, "fragments are numbered from one");
        stream.insert(stream.end(), part->data, part->data + part->size);
    }
    Require(fragments == sender.channel.waitlist[FileStream]->fragbufcount, "the announced count matches");
    Require(stream.size() > name.size() && std::memcmp(stream.data(), name.c_str(), name.size() + 1) == 0,
        "the stream starts with the terminated file name");
    stream.erase(stream.begin(), stream.begin() + static_cast<std::ptrdiff_t>(name.size()) + 1);
    if (stream.size() == data.size()) {
        Require(stream == data, "uncompressed bytes");
        return;
    }
    constexpr std::size_t HeaderBytes = 8;
    Require(stream.size() > HeaderBytes && std::memcmp(stream.data(), "BZ2\0", 4) == 0, "compression header");
    int size = 0;
    std::memcpy(&size, stream.data() + 4, sizeof(size));
    Require(size == static_cast<int>(data.size()), "announced size");
    Bytes restored(data.size());
    unsigned int restoredSize = static_cast<unsigned int>(restored.size());
    Require(BZ2_bzBuffToBuffDecompress(reinterpret_cast<char*>(restored.data()), &restoredSize,
        reinterpret_cast<char*>(stream.data()) + HeaderBytes,
        static_cast<unsigned int>(stream.size() - HeaderBytes), 0, 0) == BZ_OK && restored == data,
        "compressed bytes restore the file");
}

void FragmentLength() {
    FakeSystem system;
    for (const int length : {-1, -32768, 1401, 32767}) {
        Peer peer(&system);
        Fragment fragments[2];
        fragments[NormalStream] = {true, FragmentId(1, 1), 0, length};
        peer.Receive(1, fragments, Bytes(1500, 0x55));
        Require(peer.Packets() == 0, "a fragment length outside the buffer drops the packet");
        Require(peer.channel.incoming_sequence == 0, "a dropped packet is not acknowledged");
    }
}

void FragmentOffset() {
    FakeSystem system;
    for (const int offset : {-1, -400, 90, 5000, 32767}) {
        Peer peer(&system);
        Fragment fragments[2];
        fragments[NormalStream] = {true, FragmentId(1, 1), offset, 20};
        peer.Receive(1, fragments, Bytes(100, 0x55));
        Require(peer.Packets() == 0, "a fragment outside the datagram drops the packet");
    }
}

void FragmentOverlap() {
    FakeSystem system;
    Peer peer(&system);
    Fragment fragments[2];
    fragments[NormalStream] = {true, FragmentId(1, 1), 0, 80};
    // Removing the first stream leaves this one before the start of the payload.
    fragments[FileStream] = {true, FragmentId(1, 1), 10, 80};
    peer.Receive(1, fragments, Bytes(100, 0x55));
    Require(peer.Packets() == 0, "overlapping streams drop the packet");

    // Both streams in stock layout: reliable data, normal fragment, file fragment, unreliable data.
    fragments[NormalStream] = {true, FragmentId(1, 1), 4, 16};
    fragments[FileStream] = {true, FragmentId(1, 1), 20, 30};
    Bytes payload(4, 'r');
    payload.insert(payload.end(), 16, 'n');
    payload.insert(payload.end(), 30, 'f');
    payload.insert(payload.end(), 5, 'u');
    peer.Receive(1, fragments, payload);
    std::vector<std::string> received;
    while (NetPacket* packet = peer.channel.GetPacket()) {
        received.emplace_back(reinterpret_cast<char*>(packet->data.data),
            static_cast<std::size_t>(packet->data.maxSize));
        peer.channel.FreePacket(packet);
    }
    Require(received == std::vector<std::string>({std::string(16, 'n'), "rrrruuuuu"}),
        "the stock layout still separates fragments from the message");
}

int IncomingFragments(Peer& peer, int stream) {
    int count = 0;
    for (NetChannel::fragbuf_t* part = peer.channel.incomingbufs[stream]; part; part = part->next) {
        ++count;
    }
    return count;
}

void FragmentCount() {
    FakeSystem system;
    Peer peer(&system);
    constexpr unsigned int Flood = 20000;
    for (unsigned int number = 1; number <= Flood; ++number) {
        Fragment fragments[2];
        fragments[NormalStream] = {true, FragmentId(number, 0xffff), 0, 1};
        peer.Receive(number, fragments, Bytes(8, 0x55));
    }
    constexpr int StockMessageFragments = 65536 / 16;
    Require(IncomingFragments(peer, NormalStream) <= StockMessageFragments, "queued fragments are bounded");
}

void FragmentOrder() {
    FakeSystem system;
    Peer peer(&system);
    // A duplicate id of the head and a late second fragment.
    unsigned int sequence = 1;
    for (const unsigned int number : {1u, 3u, 4u, 2u}) {
        Fragment fragments[2];
        fragments[NormalStream] = {true, FragmentId(number, 4), 0, 4};
        peer.Receive(sequence++, fragments, Bytes(4, static_cast<unsigned char>('0' + number)));
        peer.channel.crashed = false;
    }
    bool delivered = false;
    while (NetPacket* packet = peer.channel.GetPacket()) {
        if (packet->data.maxSize == 16) {
            delivered = std::memcmp(packet->data.data, "1111222233334444", 16) == 0;
        }
        peer.channel.FreePacket(packet);
    }
    Require(delivered, "a late fragment is inserted without losing its successor");
}

void FileStreamCompletion() {
    FakeSystem system;
    Peer peer(&system);
    const Fragment none[2];
    peer.Receive(1, none, Bytes(10, 'm'), false);
    Require(peer.Packets() == 1, "an ordinary message is queued");
    for (unsigned int file = 0; file < 100; ++file) {
        Fragment fragments[2];
        fragments[FileStream] = {true, FragmentId(1, 1), 0, 8};
        peer.Receive(2 + file, fragments, Bytes(8, 'f'));
        Require(IncomingFragments(peer, FileStream) == 0, "a finished unsupported file is released");
    }
    Require(peer.Packets() == 1, "a finished file keeps waiting messages");
}

void ShortPacket() {
    FakeSystem system;
    Peer peer(&system);
    for (int size = 0; size < 8; ++size) {
        Bytes exact(static_cast<std::size_t>(size), 1);
        exact.reserve(1);
        peer.channel.ProcessIncoming(exact.data(), size);
    }
    // A fragment flag without the announced headers.
    Fragment fragments[2];
    fragments[NormalStream].present = true;
    BitBuffer packet(16);
    packet.WriteLong(1 | FragmentFlag);
    packet.WriteLong(0);
    packet.WriteByte(1);
    COM_Munge2(packet.data + 8, 1, 1);
    Bytes exact(packet.data, packet.data + 9);
    peer.channel.ProcessIncoming(exact.data(), 9);
    Require(peer.Packets() == 0 && peer.channel.incoming_sequence == 0, "truncated headers drop the packet");
}

}

bool RunChannelScenario(const std::string& scenario) {
    if (scenario == "channel-roundtrip") {
        RoundTrip();
    } else if (scenario == "channel-file") {
        CheckFileStream(RandomBytes(3000), "gfx/temp/banner.tga");
        CheckFileStream(RandomBytes(100), "gfx/temp/banner.tga");
    } else if (scenario == "channel-source-unchanged") {
        CheckFileStream(Bytes(30000, 0x21), "gfx/temp/banner.tga");
    } else if (scenario == "channel-incompressible-file") {
        CheckFileStream(RandomBytes(300000), "maps/de_example.bsp");
    } else if (scenario == "channel-long-file-name") {
        CheckFileStream(RandomBytes(3000), std::string(255, 'n'));
        CheckFileStream(RandomBytes(5), std::string(200, 'n'));
        FakeSystem system;
        Peer peer(&system);
        Bytes data = RandomBytes(3000);
        std::string name(2000, 'n');
        Require(!peer.channel.CreateFragmentsFromBuffer(data.data(), static_cast<int>(data.size()), FileStream,
            &name[0]) && peer.channel.waitlist[FileStream] == nullptr, "a name longer than one fragment is refused");
    } else if (scenario == "channel-fragment-length") {
        FragmentLength();
    } else if (scenario == "channel-fragment-offset") {
        FragmentOffset();
    } else if (scenario == "channel-fragment-overlap") {
        FragmentOverlap();
    } else if (scenario == "channel-fragment-count") {
        FragmentCount();
    } else if (scenario == "channel-fragment-order") {
        FragmentOrder();
    } else if (scenario == "channel-file-stream") {
        FileStreamCompletion();
    } else if (scenario == "channel-short-packet") {
        ShortPacket();
    } else {
        return false;
    }
    return true;
}

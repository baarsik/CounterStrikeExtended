#include "fakes.h"

#include "HLTV/common/NetChannel.h"

#include <cerrno>

namespace {

struct Datagram {
    NetAddress from;
    Bytes bytes;
};

std::deque<Datagram> receives;

constexpr int SplitHeaderBytes = 9;
constexpr int SplitPayloadBytes = 1391;

Bytes SplitPiece(int sequence, int number, int count, const Bytes& payload) {
    BitBuffer header(SplitHeaderBytes);
    header.WriteLong(static_cast<unsigned int>(-2));
    header.WriteLong(static_cast<unsigned int>(sequence));
    header.WriteByte((number << 4) + count);
    Bytes result(header.data, header.data + SplitHeaderBytes);
    result.insert(result.end(), payload.begin(), payload.end());
    return result;
}

Bytes Pattern(int size, int seed) {
    Bytes result;
    for (int index = 0; index < size; ++index) {
        result.push_back(static_cast<unsigned char>((index * 7 + seed) % 251));
    }
    return result;
}

Bytes OutOfBand(const std::string& text) {
    Bytes result(4, 0xff);
    result.insert(result.end(), text.begin(), text.end());
    return result;
}

struct SocketFixture {
    FakeSystem system;
    Network network;
    NetSocket object;

    SocketFixture() {
        network.m_System = &system;
        network.m_Sockets.Init();
        object.m_Network = &network;
        object.m_System = &system;
        object.m_Channels.Init();
        object.m_IncomingPackets.Init();
        object.m_Socket = 42;
    }

    std::vector<std::string> Queued() {
        std::vector<std::string> result;
        while (NetPacket* packet = object.ReceivePacket()) {
            result.emplace_back(reinterpret_cast<char*>(packet->data.data),
                static_cast<std::size_t>(packet->data.maxSize));
            object.FreePacket(packet);
        }
        return result;
    }
};

void Send(const NetAddress& from, const Bytes& bytes) {
    receives.push_back({from, bytes});
}

void SplitRoundTrip() {
    SocketFixture fixture;
    const NetAddress sender = MakeAddress(9);
    // The largest message a peer can split into this receiver's buffer, delivered out of order with a duplicate.
    Bytes message = OutOfBand("");
    const Bytes body = Pattern(4000 - 4, 3);
    message.insert(message.end(), body.begin(), body.end());
    for (int sequence = 1; sequence <= 3; ++sequence) {
        const Bytes first(message.begin(), message.begin() + SplitPayloadBytes);
        const Bytes second(message.begin() + SplitPayloadBytes, message.begin() + 2 * SplitPayloadBytes);
        const Bytes third(message.begin() + 2 * SplitPayloadBytes, message.end());
        Send(sender, SplitPiece(sequence, 2, 3, third));
        Send(sender, SplitPiece(sequence, 0, 3, first));
        Send(sender, SplitPiece(sequence, 0, 3, first));
        Send(sender, SplitPiece(sequence, 1, 3, second));
        while (!receives.empty()) {
            fixture.object.DispatchIncoming();
        }
        const auto queued = fixture.Queued();
        Require(queued.size() == 1 && queued[0] == std::string(body.begin(), body.end()),
            "a valid split message arrives once with its exact bytes");
    }
}

void SplitOffset() {
    SocketFixture fixture;
    // The last index the header check admits, carrying more than a routeable packet holds.
    Send(MakeAddress(9), SplitPiece(5, 4, 5, Pattern(3990, 1)));
    Send(MakeAddress(9), SplitPiece(6, 2, 3, Pattern(3990, 1)));
    fixture.object.DispatchIncoming();
    fixture.object.DispatchIncoming();
    Require(fixture.Queued().empty(), "a piece outside the reassembly buffer is dropped");
}

void SplitCount() {
    SocketFixture fixture;
    for (int count : {0, 1, 2}) {
        // A count of zero, and indexes at or past the count, never describe a message.
        Send(MakeAddress(9), SplitPiece(10 + count, count, count, OutOfBand("status")));
        fixture.object.DispatchIncoming();
    }
    while (!receives.empty()) {
        fixture.object.DispatchIncoming();
    }
    Require(fixture.Queued().empty(), "impossible split counts are dropped");
}

void SplitShort() {
    SocketFixture fixture;
    const NetAddress sender = MakeAddress(9);
    NetChannel channel;
    channel.m_System = &fixture.system;
    NetAddress target = sender;
    Require(channel.Create(&fixture.system, &fixture.object, &target), "channel");
    channel.SetConnected(true);
    // One piece holding a single byte: less than any packet header.
    Send(sender, SplitPiece(20, 0, 1, Bytes(1, 0xff)));
    fixture.object.DispatchIncoming();
    Require(channel.incomingPackets.CountElements() == 0, "a reassembled packet needs a full header");
    channel.Close();
}

void SplitSender() {
    SocketFixture fixture;
    const NetAddress server = MakeAddress(9);
    const NetAddress other = MakeAddress(66);
    NetChannel channel;
    NetAddress target = server;
    Require(channel.Create(&fixture.system, &fixture.object, &target), "channel");
    channel.SetConnected(true);

    Bytes message = OutOfBand("");
    const Bytes body = Pattern(2000, 3);
    message.insert(message.end(), body.begin(), body.end());
    const Bytes first(message.begin(), message.begin() + SplitPayloadBytes);
    const Bytes second(message.begin() + SplitPayloadBytes, message.end());
    Send(server, SplitPiece(7, 0, 2, first));
    // Another address reuses and changes the sequence number between the two pieces.
    Send(other, SplitPiece(7, 1, 2, Bytes(second.size(), 0x41)));
    Send(other, SplitPiece(8, 0, 2, Bytes(SplitPayloadBytes, 0x41)));
    Send(server, SplitPiece(7, 1, 2, second));
    while (!receives.empty()) {
        fixture.object.DispatchIncoming();
    }
    NetPacket* packet = channel.GetPacket();
    Require(packet != nullptr && packet->data.maxSize == static_cast<int>(body.size())
        && std::memcmp(packet->data.data, body.data(), body.size()) == 0,
        "another address cannot disturb a connected peer's split message");
    channel.FreePacket(packet);
    Require(channel.GetPacket() == nullptr, "only the peer's own message is delivered");
    channel.Close();
}

void DroppedDatagram() {
    SocketFixture fixture;
    const NetAddress sender = MakeAddress(9);
    const NetAddress stranger = MakeAddress(66);
    Send(stranger, Bytes());
    Send(stranger, Bytes(2, 1));
    Send(stranger, SplitPiece(3, 0, 2, Pattern(100, 1)));
    Send(stranger, SplitPiece(3, 9, 2, Pattern(100, 1)));
    Send(stranger, Bytes(sizeof(fixture.object.m_Buffer), 1));
    Send(sender, OutOfBand("first"));
    Send(sender, OutOfBand("second"));
    Require(fixture.object.DispatchIncoming() == 2 && receives.empty(),
        "discarded datagrams do not postpone the ones behind them");
    Require(fixture.Queued() == std::vector<std::string>({"first", "second"}), "order is kept");
}

void QueueLimit() {
    SocketFixture fixture;
    constexpr int Flood = 5000;
    for (int index = 0; index < Flood; ++index) {
        Send(MakeAddress(66), OutOfBand("i"));
    }
    while (!receives.empty()) {
        fixture.object.DispatchIncoming();
    }
    const auto queued = fixture.Queued();
    Require(queued.size() >= 256 && queued.size() < Flood, "queued out-of-band packets are bounded");
}

}

TestTransfer CseRecvFrom(TestSocket, TestData* data,
#ifdef _WIN32
    int length,
#else
    std::size_t length,
#endif
    int, sockaddr* address, TestLength*) {
    if (receives.empty()) {
#ifdef _WIN32
        WSASetLastError(WSAEWOULDBLOCK);
#endif
        errno = EWOULDBLOCK;
        return -1;
    }
    Datagram datagram = receives.front();
    receives.pop_front();
    datagram.from.ToSockadr(address);
    const std::size_t size = std::min(datagram.bytes.size(), static_cast<std::size_t>(length));
    if (size != 0) {
        std::memcpy(data, datagram.bytes.data(), size);
    }
    return static_cast<TestTransfer>(size);
}

// The scenarios only receive.
TestSocket CseSocket(int, int, int) {
    return static_cast<TestSocket>(-1);
}
TestTransfer CseSendTo(TestSocket, const TestData*,
#ifdef _WIN32
    int length,
#else
    std::size_t length,
#endif
    int, const sockaddr*, TestLength) {
    return static_cast<TestTransfer>(length);
}
int CseSetSocketOption(TestSocket, int, int,
#ifdef _WIN32
    const char*,
#else
    const void*,
#endif
    TestLength) {
    return 0;
}
int CseBind(TestSocket, const sockaddr*, TestLength) {
    return -1;
}
int CseShutdown(TestSocket, int) {
    return 0;
}
int CseCloseSocket(TestSocket) {
    return 0;
}
void CsePerror(const char*) {}
#ifdef _WIN32
int CseIoctlSocket(SOCKET, long, u_long*) {
    return 0;
}
int CseGetHostname(char*, int) {
    return -1;
}
int CseStartup(WORD, LPWSADATA) {
    return -1;
}
int CseCleanup() {
    return -1;
}
#else
int CseIoctlSocket(int, unsigned long, ...) {
    return 0;
}
int CseGetHostname(char*, std::size_t) {
    return -1;
}
#endif
hostent* CseGetHostByName(const char*) {
    return nullptr;
}

bool RunSocketScenario(const std::string& scenario) {
    if (scenario == "socket-split-roundtrip") {
        SplitRoundTrip();
    } else if (scenario == "socket-split-offset") {
        SplitOffset();
    } else if (scenario == "socket-split-count") {
        SplitCount();
    } else if (scenario == "socket-split-short") {
        SplitShort();
    } else if (scenario == "socket-split-sender") {
        SplitSender();
    } else if (scenario == "socket-dropped-datagram") {
        DroppedDatagram();
    } else if (scenario == "socket-queue-limit") {
        QueueLimit();
    } else {
        return false;
    }
    return true;
}

#include "engine_bindings.h"

#include "client.h"
#include "mem.h"
#include "net_chan_fragments.h"
#include "protocol.h"

#include <bzlib.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <random>

extern cvar_t sv_filetransfercompression;
extern cvar_t sv_filetransfermaxsize;

namespace {

constexpr int PacketHeaderBytes = 8;
constexpr unsigned int ReliableBit = 1u << 31;
constexpr unsigned int FragmentBit = 1u << 30;
constexpr char CustomizationName[] = "!MD50123456789abcdef0123456789abcdef";

int checks = 0;
int chunkBytes = 1024;
netchan_t server;

void Require(bool condition, const char* expression, int line) {
    ++checks;
    if (!condition) {
        std::fprintf(stderr, "line %d: %s\n", line, expression);
        std::exit(1);
    }
}
#define CHECK(expression) Require(!!(expression), #expression, __LINE__)

int ChunkSize(void*) {
    return chunkBytes;
}

netadr_t Address(unsigned short port) {
    netadr_t address{};
    address.type = NA_IP;
    address.port = port;
    return address;
}

const netadr_t ServerAddress = Address(1);
const netadr_t ClientAddress = Address(2);

struct Received {
    std::string name;
    std::string bytes;
    bool failed;
};
std::vector<Received> received;

void Reset() {
    Netchan_Clear(&server);
    Netchan_Clear(&cls.netchan);
    CHECK(liveAllocations == 0);
    CHECK(openFiles == 0);
    Netchan_Setup(NS_SERVER, &server, ClientAddress, 0, nullptr, ChunkSize);
    Netchan_Setup(NS_CLIENT, &cls.netchan, ServerAddress, 0, nullptr, ChunkSize);
    gameFiles.clear();
    downloadedFiles.clear();
    reservedFiles.clear();
    received.clear();
    sentPackets.clear();
    consoleText.clear();
    storeWrites = true;
    shortWriteBytes = 0;
    filesWritten = 0;
    chunkBytes = 1024;
    sv_filetransfercompression.value = 1.0f;
    sv_filetransfermaxsize.value = 10485760.0f;
}

int Request(const std::string& name) {
    std::vector<char> text(name.begin(), name.end());
    text.push_back('\0');
    const int queued = Netchan_CreateFileFragments(TRUE, &server, text.data());
    if (queued) {
        Netchan_FragSend(&server);
    }
    return queued;
}

std::string TransmitFrom(netchan_t* channel) {
    sentPackets.clear();
    byte none = 0;
    Netchan_Transmit(channel, 0, &none);
    CHECK(sentPackets.size() == 1);
    return sentPackets.front();
}

// One packet from the server and the acknowledgment. A lost packet is not delivered.
std::string Exchange(bool lost = false) {
    const std::string packet = TransmitFrom(&server);
    if (!lost) {
        ReceivePacket(packet, ServerAddress);
        const qboolean payload = Netchan_Process(&cls.netchan);
        while (payload && msg_readcount < net_message.cursize) {
            const int command = MSG_ReadByte();
            if (command == svc_filetxferfailed) {
                received.push_back({MSG_ReadString(), "", true});
            }
        }
        if (cls.netchan.incomingready[FRAG_FILE_STREAM] && Netchan_CopyFileFragments(&cls.netchan)) {
            const std::string name = cls.netchan.incomingfilename;
            if (name[0] == '!') {
                received.push_back({name, std::string(static_cast<char*>(cls.netchan.tempbuffer),
                    static_cast<std::size_t>(cls.netchan.tempbuffersize)), false});
                Mem_Free(cls.netchan.tempbuffer);
                cls.netchan.tempbuffer = nullptr;
            } else {
                received.push_back({name, downloadedFiles[name], false});
                downloadedFiles.erase(name);
            }
        }
    }
    ReceivePacket(TransmitFrom(&cls.netchan), ClientAddress);
    Netchan_Process(&server);
    return packet;
}

bool Busy() {
    return server.fragbufs[FRAG_FILE_STREAM] || server.waitlist[FRAG_FILE_STREAM] || server.reliable_length ||
        server.message.cursize;
}

void Finish() {
    for (int packet = 0; Busy(); ++packet) {
        CHECK(packet < 200000);
        Exchange();
    }
}

std::string Text(int bytes) {
    std::string text;
    for (int index = 0; index < bytes; ++index) {
        text.push_back(static_cast<char>('a' + index / 7 % 26));
    }
    return text;
}

std::string Noise(int bytes, unsigned int seed = 1) {
    std::mt19937 random(seed);
    std::string noise;
    for (int index = 0; index < bytes; ++index) {
        noise.push_back(static_cast<char>(random()));
    }
    return noise;
}

std::string Compress(const std::string& bytes) {
    std::string output(bytes.size(), '\0');
    unsigned int size = static_cast<unsigned int>(output.size());
    std::string input = bytes;
    if (bytes.empty() || BZ2_bzBuffToBuffCompress(output.data(), &size, input.data(),
            static_cast<unsigned int>(input.size()), 9, 0, 30) != BZ_OK) {
        return "";
    }
    output.resize(size);
    return output;
}

// The fragments a stock server sends: a header with the name, the codec and the full size, then the data, cut at the
// chunk size. The header is not split.
std::vector<std::string> ExpectedFragments(const std::string& name, const std::string& bytes, bool compress) {
    std::string data = compress ? Compress(bytes) : "";
    const bool compressed = !data.empty();
    if (!compressed) {
        data = bytes;
    }
    std::string first = name + '\0' + (compressed ? "bz2" : "uncompressed") + '\0';
    for (unsigned int shift = 0; shift < 32; shift += 8) {
        first.push_back(static_cast<char>(bytes.size() >> shift));
    }

    // Data as long as the first chunk or shorter still leaves room for the header.
    const std::size_t chunk = static_cast<std::size_t>(chunkBytes);
    const std::size_t firstChunk = std::min(chunk, data.size());
    const std::size_t firstData = firstChunk > first.size() ? firstChunk - first.size() : 0;
    std::vector<std::string> fragments = {first + data.substr(0, firstData)};
    for (std::size_t position = firstData; position < data.size(); position += chunk) {
        fragments.push_back(data.substr(position, chunk));
    }
    return fragments;
}

unsigned int ReadLong(const std::string& packet, std::size_t offset) {
    unsigned int value = 0;
    for (unsigned int index = 0; index < 4; ++index) {
        value |= static_cast<unsigned int>(static_cast<byte>(packet[offset + index])) << (8 * index);
    }
    return value;
}

// Sends the queued transfer with nothing else to send and compares every packet.
void CheckWire(const std::vector<std::string>& expected) {
    for (std::size_t index = 0; index < expected.size(); ++index) {
        const std::string packet = Exchange();
        constexpr std::size_t FragmentHeader = PacketHeaderBytes + 1;
        CHECK((ReadLong(packet, 0) & (ReliableBit | FragmentBit)) == (ReliableBit | FragmentBit));
        CHECK(packet[PacketHeaderBytes] == 0);
        CHECK(packet[FragmentHeader] == 1);
        CHECK(ReadLong(packet, FragmentHeader + 1) == ((index + 1) << 16 | expected.size()));
        const unsigned int placement = ReadLong(packet, FragmentHeader + 5);
        CHECK((placement & 0xffff) == 0);
        CHECK(placement >> 16 == expected[index].size());
        CHECK(packet.substr(FragmentHeader + 9, expected[index].size()) == expected[index]);
    }
}

void TestFileFragments() {
    std::vector<int> sizes;
    for (int size = 1; size <= 80; ++size) {
        sizes.push_back(size);
    }
    for (int size : {255, 256, 257, 1023, 1024, 1025, 2048, 5000, 40000}) {
        sizes.push_back(size);
    }
    for (int chunk : {16, 256, 1024}) {
        for (int size : sizes) {
            for (int kind = 0; kind < 6; ++kind) {
                Reset();
                chunkBytes = chunk;
                const std::string bytes = kind % 3 == 0 ? Text(size) : kind % 3 == 1 ? Noise(size)
                    : std::string(static_cast<std::size_t>(size), 'x');
                sv_filetransfercompression.value = kind < 3 ? 1.0f : 0.0f;
                gameFiles["a.txt"].bytes = bytes;
                CHECK(Request("a.txt"));
                CheckWire(ExpectedFragments("a.txt", bytes, kind < 3));
                CHECK(received.size() == 1);
                CHECK(received[0].name == "a.txt" && received[0].bytes == bytes);
                CHECK(!Busy());
            }
        }
    }
}

void TestBufferFragments() {
    char name[sizeof(CustomizationName)];
    std::memcpy(name, CustomizationName, sizeof(name));
    for (int size : {1, 44, 45, 46, 1024, 5000, 65536}) {
        for (int kind = 0; kind < 3; ++kind) {
            Reset();
            std::string bytes = kind == 0 ? Text(size) : kind == 1 ? Noise(size)
                : std::string(static_cast<std::size_t>(size), 'x');
            const std::string original = bytes;
            Netchan_CreateFileFragmentsFromBuffer(TRUE, &server, name, reinterpret_cast<byte*>(bytes.data()), size);
            CHECK(bytes == original);
            // Only the queue record and the fragments may stay allocated.
            const std::vector<std::string> expected = ExpectedFragments(name, bytes, true);
            CHECK(liveAllocations == expected.size() + 1);
            Netchan_FragSend(&server);
            CheckWire(expected);
            CHECK(received.size() == 1);
            CHECK(received[0].name == name && received[0].bytes == bytes);
        }
    }
}

void TestWaitingFiles() {
    Reset();
    gameFiles["big.bsp"].bytes = Noise(300000);
    gameFiles["small.txt"].bytes = Text(3000);
    char name[sizeof(CustomizationName)];
    std::memcpy(name, CustomizationName, sizeof(name));
    std::string logo = Noise(1900);

    // A repeated request is answered again: a client waits for one file per request.
    CHECK(Request("big.bsp"));
    const std::size_t active = liveAllocations;
    CHECK(Request("small.txt"));
    CHECK(Netchan_CreateFileFragmentsFromBuffer(TRUE, &server, name, reinterpret_cast<byte*>(logo.data()), 1900));
    CHECK(Request("big.bsp"));
    CHECK(Request("small.txt"));
    // Each waiting file holds one small record. The logo holds its record and two fragments.
    CHECK(liveAllocations == active + 3 + 3);
    Finish();
    CHECK(received.size() == 5);
    const char* const order[] = {"big.bsp", "small.txt", name, "big.bsp", "small.txt"};
    for (std::size_t index = 0; index < received.size(); ++index) {
        CHECK(received[index].name == order[index]);
        CHECK(!received[index].failed);
        CHECK(received[index].bytes == (order[index][0] == '!' ? logo : gameFiles[order[index]].bytes));
    }

    // The chunk size is the one at the time of the request.
    Reset();
    gameFiles["a.txt"].bytes = Noise(4000);
    gameFiles["b.txt"].bytes = Noise(4000);
    CHECK(Request("a.txt"));
    chunkBytes = 256;
    CHECK(Request("b.txt"));
    chunkBytes = 1024;
    CheckWire(ExpectedFragments("a.txt", gameFiles["a.txt"].bytes, true));
    chunkBytes = 256;
    const std::vector<std::string> second = ExpectedFragments("b.txt", gameFiles["b.txt"].bytes, true);
    chunkBytes = 512;
    CheckWire(second);
    CHECK(received.size() == 2);

    // Clearing the channel, as a level change does, releases what waits. Reset checks the allocations.
    CHECK(Request("a.txt"));
    CHECK(Request("b.txt"));
    Netchan_Clear(&server);
    CHECK(!server.waitlist[FRAG_FILE_STREAM] && !server.fragbufs[FRAG_FILE_STREAM]);
    Reset();
}

void TestQueueLimits() {
    Reset();
    gameFiles["a.txt"].bytes = Noise(100);
    CHECK(Request("a.txt"));
    for (int index = 0; index < netchan_fragments::MaxWaitingFiles; ++index) {
        CHECK(Request("a.txt"));
    }
    CHECK(!Request("a.txt"));

    char name[sizeof(CustomizationName)];
    std::memcpy(name, CustomizationName, sizeof(name));
    byte logo[1024] = {};
    for (int index = 0; index < netchan_fragments::MaxWaitingBuffers; ++index) {
        CHECK(Netchan_CreateFileFragmentsFromBuffer(TRUE, &server, name, logo, sizeof(logo)));
    }
    CHECK(!Netchan_CreateFileFragmentsFromBuffer(TRUE, &server, name, logo, sizeof(logo)));
    CHECK(!Netchan_CreateFileFragmentsFromBuffer(TRUE, &server, name, logo, 0));
    Finish();
    CHECK(received.size() ==
        static_cast<std::size_t>(1 + netchan_fragments::MaxWaitingFiles + netchan_fragments::MaxWaitingBuffers));
    CHECK(Request("a.txt"));
}

void TestRefusedFiles() {
    Reset();
    CHECK(!Request("missing.txt"));
    gameFiles["maps"].directory = true;
    gameFiles["maps"].bytes = std::string(96, 'd');
    for (float compression : {0.0f, 1.0f}) {
        sv_filetransfercompression.value = compression;
        CHECK(!Request("maps"));
        CHECK(gameFiles.count("maps.ztmp") == 0);
    }
    gameFiles["large.txt"].bytes = Text(101);
    sv_filetransfermaxsize.value = 100.0f;
    CHECK(!Request("large.txt"));
    CHECK(!Busy());
}

void TestCompressedCopies() {
    const std::string bytes = Text(20000);
    Reset();
    gameFiles["a.txt"].bytes = bytes;
    CHECK(Request("a.txt"));
    CHECK(Request("a.txt"));
    Finish();
    CHECK(filesWritten == 1);
    CHECK(gameFiles["a.txt.ztmp"].bytes == Compress(bytes));
    CHECK(received.size() == 2 && received[1].bytes == bytes);

    // Without a complete compressed copy the file is sent as it is.
    for (int missing : {0, 1}) {
        Reset();
        storeWrites = missing != 0;
        shortWriteBytes = missing;
        gameFiles["a.txt"].bytes = bytes;
        CHECK(Request("a.txt"));
        CheckWire(ExpectedFragments("a.txt", bytes, false));
        CHECK(gameFiles.count("a.txt.ztmp") == 0);
        CHECK(received.size() == 1 && received[0].bytes == bytes);
    }
}

void TestVanishedFiles() {
    // A file that is gone when its turn comes is reported, and the next one is sent.
    Reset();
    gameFiles["a.txt"].bytes = Noise(3000);
    gameFiles["b.txt"].bytes = Noise(3000);
    gameFiles["c.txt"].bytes = Noise(3000);
    CHECK(Request("a.txt"));
    CHECK(Request("b.txt"));
    CHECK(Request("c.txt"));
    gameFiles.erase("b.txt");
    Finish();
    CHECK(received.size() == 3);
    CHECK(received[1].name == "b.txt" && received[1].failed);
    CHECK(received[2].name == "c.txt" && received[2].bytes == gameFiles["c.txt"].bytes);

    // The report waits for room in the reliable buffer.
    Reset();
    gameFiles["a.txt"].bytes = Noise(10);
    gameFiles["b.txt"].bytes = Noise(10);
    CHECK(Request("a.txt"));
    CHECK(Request("b.txt"));
    gameFiles.erase("b.txt");
    Exchange();
    while (SZ_HasSpace(&server.message, 1)) {
        MSG_WriteByte(&server.message, svc_nop);
    }
    Netchan_FragSend(&server);
    CHECK(server.waitlist[FRAG_FILE_STREAM]);
    CHECK(server.message.cursize == server.message.maxsize);
    SZ_Clear(&server.message);
    Finish();
    CHECK(received.size() == 2);
    CHECK(received[1].name == "b.txt" && received[1].failed);
}

// The client goes on after a file it cannot store only if it has an HTTP copy in reserve.
void TestReservedFiles() {
    for (bool reserved : {false, true}) {
        Reset();
        gameFiles["a.txt"].bytes = Noise(3000);
        if (reserved) {
            reservedFiles.insert("a.txt");
        }
        cl_allow_download.value = 0.0f;
        CHECK(Request("a.txt"));
        Finish();
        cl_allow_download.value = 1.0f;
        CHECK(received.size() == (reserved ? 1u : 0u));
        CHECK(!reserved || received[0].name == "a.txt");
    }
}

// Files are read when each fragment is sent, so a change can stop a transfer that has begun.
void TestStoppedTransfers() {
    const std::string next = Noise(2500, 9);
    for (int cause = 0; cause < 2; ++cause) {
        for (int sent = 0; sent < 3; ++sent) {
            for (int pattern = 0; pattern < 64; ++pattern) {
                Reset();
                sv_filetransfercompression.value = 0.0f;
                gameFiles["a.txt"].bytes = Noise(5000);
                gameFiles["b.txt"].bytes = next;
                CHECK(Request("a.txt"));
                CHECK(Request("b.txt"));
                for (int packet = 0; packet < sent; ++packet) {
                    Exchange();
                }
                if (cause == 0) {
                    gameFiles.erase("a.txt");
                } else {
                    gameFiles["a.txt"].bytes.resize(10);
                }

                const int reliableSequence = server.reliable_sequence;
                const std::string packet = Exchange((pattern & 1) != 0);
                CHECK((ReadLong(packet, 0) & (ReliableBit | FragmentBit)) == 0);
                CHECK(server.reliable_sequence == reliableSequence);
                for (int bit = 1; bit < 6; ++bit) {
                    Exchange((pattern >> bit & 1) != 0);
                }
                Finish();
                CHECK(received.size() == 2);
                CHECK(received[0].name == "a.txt" && received[0].failed);
                CHECK(received[1].name == "b.txt" && received[1].bytes == next);
            }
        }
    }

    // Reliable data in the same packet is still delivered once.
    Reset();
    sv_filetransfercompression.value = 0.0f;
    gameFiles["a.txt"].bytes = Noise(5000);
    CHECK(Request("a.txt"));
    gameFiles.erase("a.txt");
    MSG_WriteByte(&server.message, svc_filetxferfailed);
    MSG_WriteString(&server.message, "marker");
    CHECK(ReadLong(Exchange(), 0) & ReliableBit);
    Finish();
    CHECK(received.size() == 2);
    CHECK(received[0].name == "marker");
    CHECK(received[1].name == "a.txt" && received[1].failed);
}

void TestSharedMessage() {
    Reset();
    std::string text = Text(6000);
    const std::string original = text;
    sizebuf_t message{};
    message.buffername = "shared";
    message.data = reinterpret_cast<byte*>(text.data());
    message.maxsize = static_cast<int>(text.size());
    message.cursize = message.maxsize;
    Netchan_CreateFragments(TRUE, &server, &message);
    CHECK(text == original);
    CHECK(message.cursize == message.maxsize);

    std::string wire;
    const fragbufwaiting_t* wait = server.waitlist[FRAG_NORMAL_STREAM];
    CHECK(wait);
    for (const fragbuf_t* part = wait->fragbufs; part; part = part->next) {
        wire.append(reinterpret_cast<const char*>(part->frag_message.data),
            static_cast<std::size_t>(part->frag_message.cursize));
    }
    CHECK(wire == std::string("BZ2\0", 4) + Compress(original));

    Netchan_FragSend(&server);
    while (!cls.netchan.incomingready[FRAG_NORMAL_STREAM]) {
        ReceivePacket(TransmitFrom(&server), ServerAddress);
        Netchan_Process(&cls.netchan);
        if (cls.netchan.incomingready[FRAG_NORMAL_STREAM]) {
            break;
        }
        ReceivePacket(TransmitFrom(&cls.netchan), ClientAddress);
        Netchan_Process(&server);
    }
    CHECK(Netchan_CopyNormalFragments(&cls.netchan));
    CHECK(std::string(reinterpret_cast<char*>(net_message.data), static_cast<std::size_t>(net_message.cursize)) ==
        original);

    // Messages shorter than the compression header.
    for (int size = 1; size <= 5; ++size) {
        Reset();
        std::string small = Noise(8);
        message.data = reinterpret_cast<byte*>(small.data());
        message.maxsize = 8;
        message.cursize = size;
        Netchan_CreateFragments(TRUE, &server, &message);
        CHECK(small == Noise(8) && message.cursize == size);
    }
}

// Writes every packet of a fixed set of sessions, to compare two versions of the channel source.
void WriteTranscript(const char* path) {
    std::ofstream output(path, std::ios::binary);
    std::mt19937 random(7);
    for (int session = 0; session < 400; ++session) {
        Reset();
        chunkBytes = random() % 2 ? 1024 : 256;
        sv_filetransfercompression.value = random() % 4 ? 1.0f : 0.0f;
        storeWrites = random() % 5 != 0;
        const int files = 1 + static_cast<int>(random() % 6);
        for (int file = 0; file < files; ++file) {
            const std::string name = "f" + std::to_string(file) + ".dat";
            const int size = 60 + static_cast<int>(random() % 30000);
            gameFiles[name].bytes = random() % 2 ? Noise(size, random()) : Text(size);
        }
        for (int step = 0; step < 1000000; ++step) {
            if (step < 12) {
                const unsigned int action = random() % 8;
                if (action < 5) {
                    Request("f" + std::to_string(random() % files) + ".dat");
                } else if (action == 5) {
                    char name[sizeof(CustomizationName)];
                    std::memcpy(name, CustomizationName, sizeof(name));
                    std::string logo = Noise(1024 + static_cast<int>(random() % 9000), random());
                    Netchan_CreateFileFragmentsFromBuffer(TRUE, &server, name, reinterpret_cast<byte*>(logo.data()),
                        static_cast<int>(logo.size()));
                } else if (action == 6) {
                    std::string text = Text(static_cast<int>(random() % 5000) + 1);
                    sizebuf_t message{};
                    message.buffername = "message";
                    message.data = reinterpret_cast<byte*>(text.data());
                    message.maxsize = message.cursize = static_cast<int>(text.size());
                    Netchan_CreateFragments(TRUE, &server, &message);
                }
            }
            if (random() % 3 == 0) {
                const int bytes = static_cast<int>(random() % 900);
                for (int index = 0; index < bytes && SZ_HasSpace(&server.message, 1); ++index) {
                    MSG_WriteByte(&server.message, svc_nop);
                }
            }
            const std::string packet = TransmitFrom(&server);
            output << packet.size() << ':' << packet;
            if (random() % 5) {
                ReceivePacket(packet, ServerAddress);
                Netchan_Process(&cls.netchan);
                Netchan_FlushIncoming(&cls.netchan, FRAG_NORMAL_STREAM);
            }
            ReceivePacket(TransmitFrom(&cls.netchan), ClientAddress);
            Netchan_Process(&server);
            if (step >= 12 && !Busy() && !server.fragbufs[0] && !server.waitlist[0]) {
                break;
            }
        }
        Netchan_Clear(&server);
        Netchan_Clear(&cls.netchan);
        liveAllocations = 0;
    }
    CHECK(output.good());
}

struct Test {
    const char* name;
    void (*run)();
};

constexpr Test Tests[] = {
    {"file-fragments", TestFileFragments},
    {"buffer-fragments", TestBufferFragments},
    {"waiting-files", TestWaitingFiles},
    {"queue-limits", TestQueueLimits},
    {"refused-files", TestRefusedFiles},
    {"compressed-copies", TestCompressedCopies},
    {"vanished-files", TestVanishedFiles},
    {"reserved-files", TestReservedFiles},
    {"stopped-transfers", TestStoppedTransfers},
    {"shared-message", TestSharedMessage},
};

} // namespace

int main(int argumentCount, char** arguments) {
    if (argumentCount == 3 && std::strcmp(arguments[1], "--transcript") == 0) {
        WriteTranscript(arguments[2]);
        return 0;
    }
    for (const Test& test : Tests) {
        if (argumentCount < 2 || std::strcmp(arguments[1], test.name) == 0) {
            test.run();
        }
    }
    std::printf("%d checks passed\n", checks);
    return 0;
}

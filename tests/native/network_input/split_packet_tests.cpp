// Actual split packet reassembly from src/engine/net_ws.cpp.
#include "check.h"

#include "net.h"

#include <cstdint>
#include <cstring>
#include <map>
#include <random>
#include <string>
#include <vector>

cvar_t net_showpackets = {"net_showpackets", "0", 0, 0.0f, nullptr};
netadr_t in_from;

void Con_Printf(const char*, ...) {
}

qboolean NET_CompareAdr(netadr_t first, netadr_t second) {
    return first.type == second.type && std::memcmp(first.ip, second.ip, sizeof(first.ip)) == 0 &&
        first.port == second.port;
}

#include "actual_split_packets.inc"

namespace {

netadr_t Address(int host) {
    netadr_t address{};
    address.type = NA_IP;
    address.ip[3] = static_cast<unsigned char>(host);
    address.port = 27015;
    return address;
}

const netadr_t Server = Address(1);
const netadr_t Stranger = Address(2);

std::string Part(int sequence, int number, int count, const std::string& payload) {
    SPLITPACKET header{};
    header.netID = SPLIT_PACKET_ID;
    header.sequenceNumber = sequence;
    header.packetID = static_cast<byte>(number << SPLIT_PACKET_NUMBER_SHIFT | count);
    return std::string(reinterpret_cast<const char*>(&header), sizeof(header)) + payload;
}

std::vector<std::string> Split(int sequence, const std::string& packet) {
    const int count = static_cast<int>((packet.size() + SPLIT_PAYLOAD_BYTES - 1) / SPLIT_PAYLOAD_BYTES);
    std::vector<std::string> parts;
    for (int number = 0; number < count; ++number) {
        parts.push_back(Part(sequence, number, count,
            packet.substr(static_cast<std::size_t>(number) * SPLIT_PAYLOAD_BYTES, SPLIT_PAYLOAD_BYTES)));
    }
    return parts;
}

bool Receive(const std::string& part, const netadr_t& from, std::string& packet) {
    static std::vector<char> data(MAX_NETWORK_MESSAGE_BYTES);
    std::memcpy(data.data(), part.data(), part.size());
    int length = -1;
    in_from = from;
    if (!NET_GetLong(data.data(), static_cast<int>(part.size()), &length)) {
        return false;
    }
    CHECK(length >= 0 && length <= MAX_RECEIVE_PACKET_BYTES);
    packet.assign(data.data(), static_cast<std::size_t>(length));
    return true;
}

std::string Noise(std::mt19937& random, int bytes) {
    std::string text;
    for (int index = 0; index < bytes; ++index) {
        text.push_back(static_cast<char>(random()));
    }
    return text;
}

// One sender with lost, repeated and reordered parts: every complete packet arrives as it was sent.
void TestSingleSender() {
    std::mt19937 random(3);
    int sequence = 1;
    int completed = 0;
    std::map<std::string, bool> known;
    for (int round = 0; round < 4000; ++round) {
        const std::string packet = Noise(random, 1401 + static_cast<int>(random() % 4600));
        std::vector<std::string> parts = Split(sequence++, packet);
        const bool lossy = random() % 4 == 0;
        if (random() % 2) {
            std::swap(parts.front(), parts.back());
        }
        if (lossy) {
            parts.erase(parts.begin() + static_cast<int>(random() % parts.size()));
        } else if (random() % 2) {
            parts.insert(parts.begin() + 1, parts.front());
        }
        std::string output;
        for (std::size_t index = 0; index < parts.size(); ++index) {
            const bool complete = Receive(parts[index], Server, output);
            CHECK(complete == (!lossy && index + 1 == parts.size()));
        }
        if (!lossy) {
            CHECK(output == packet);
            ++completed;
        }
    }
    CHECK(completed > 2000);
}

void TestForeignParts() {
    std::mt19937 random(4);
    const std::string packet = Noise(random, 3000);
    const std::string forged = Noise(random, SPLIT_PAYLOAD_BYTES);
    std::string output;
    for (int number = 0; number < 3; ++number) {
        const std::vector<std::string> parts = Split(900000 + number, packet);
        for (int index = 0; index < 3; ++index) {
            if (index != number) {
                CHECK(!Receive(parts[static_cast<std::size_t>(index)], Server, output));
            }
        }
        // A part from another address neither completes the packet nor takes the place of the missing part.
        CHECK(!Receive(Part(900000 + number, number, 3, forged), Stranger, output));
        CHECK(!Receive(parts[static_cast<std::size_t>(number)], Server, output));
        for (const int index : {(number + 1) % 3, (number + 2) % 3}) {
            const bool complete = Receive(parts[static_cast<std::size_t>(index)], Server, output);
            CHECK(complete == (index == (number + 2) % 3));
        }
        CHECK(output == packet);
    }
}

void TestMalformedParts() {
    std::mt19937 random(5);
    std::string output;
    const std::string packet = Noise(random, 2000);
    for (const std::string& part : Split(1000000, packet)) {
        Receive(part, Server, output);
    }
    CHECK(output == packet);
    for (int number = 0; number < 16; ++number) {
        for (int count = 0; count < 16; ++count) {
            if (count == 0 || count > MAX_SPLIT_PACKETS || number >= count) {
                CHECK(!Receive(Part(1000001, number, count, "x"), Server, output));
            }
        }
    }
    CHECK(!Receive(Part(1000002, 0, 2, ""), Server, output));
    CHECK(!Receive(Part(-1, 0, 1, "x"), Server, output) || output == "x");

    for (int round = 0; round < 300000; ++round) {
        const std::string part = Part(static_cast<int>(random() % 5) - 2, static_cast<int>(random() % 16),
            static_cast<int>(random() % 16), std::string(random() % 1500, 'z'));
        Receive(part, random() % 8 ? Server : Stranger, output);
    }
}

} // namespace

int main() {
    TestSingleSender();
    TestForeignParts();
    TestMalformedParts();
    std::printf("split packets passed\n");
    return 0;
}

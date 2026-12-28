#include "production_boundary.h"
#include <climits>
#include <cstring>
#include <string>

namespace {
constexpr std::size_t LongestWithMarker = 248;

// Returns what the connection request adds to player settings of this length.
std::string AddedUserinfo(std::size_t length, bool serverForms = true) {
    constexpr char Key[] = "\\name\\";
    ResetFixture();
    fixtureServerForms = serverForms;
    cls.authprotocol = PROTOCOL_HASHEDCDKEY;
    const std::string userinfo = Key + std::string(length - (sizeof(Key) - 1), 'x');
    std::strcpy(cls.userinfo, userinfo.c_str());
    CL_SendConnectPacket();
    Require(userinfo == cls.userinfo, "the player settings stay unchanged");
    const std::string packet(capturedPacket.begin(), capturedPacket.end());
    const std::size_t begin = packet.find(Key);
    Require(begin != std::string::npos, "the request contains the player settings");
    const std::string sent = packet.substr(begin, packet.find('"', begin) - begin);
    Require(sent.compare(0, userinfo.size(), userinfo) == 0, "the request contains all player settings");
    return sent.substr(userinfo.size());
}

void TestClientMarkerRoom() {
    Require(AddedUserinfo(LongestWithMarker) == "\\*cse\\1", "the marker fills the last bytes");
    Require(fixtureConsole.empty(), "no message when the marker fits");
    Require(AddedUserinfo(LongestWithMarker + 1).empty(), "without room the settings are sent as they are");
    Require(fixtureConsole.find("No room in your player settings") == 0, "the player learns that there is no room");
}

// The marker promises server forms, which the client library of Half-Life does not have.
void TestClientWithoutServerForms() {
    for (const std::size_t length : {LongestWithMarker, LongestWithMarker + 1}) {
        Require(AddedUserinfo(length, false).empty(), "a client without server forms sends no marker");
        Require(fixtureConsole.empty(), "and has nothing to report");
    }
}
}

int main() {
    ResetFixture();
    cls.challenge = -1234567;
    cls.authprotocol = PROTOCOL_STEAM;
    cls.GameServerSteamID = 0x0110000100000001ULL;
    cls.isVAC2Secure = true;
    FakeSteamUser().ticketSize = 128;
    CL_SendConnectPacket();
    Require(capturedPacket.size() > 128, "Steam connect packet captured");
    const char* header = reinterpret_cast<const char*>(capturedPacket.data());
    constexpr char ExpectedHeader[] = "\xff\xff\xff\xff" "connect 48 -1234567 \"\\prot\\3\\unique\\-1\\raw\\steam\\cdkey\\f528764d624db129b32c21fbca0cb8d6\" \"\\name\\CSE Native Auth Fixture\\rate\\25000\\cl_updaterate\\20\\cl_lw\\1\\cl_lc\\1\\*cse\\1\"\n";
    Require(capturedPacket.size() == sizeof(ExpectedHeader) - 1 + 128, "exact protocol packet extent");
    Require(std::memcmp(header, ExpectedHeader, sizeof(ExpectedHeader) - 1) == 0, "exact legacy header encoding");
    Require(capturedPacket[sizeof(ExpectedHeader) - 1] == 0xa5, "ticket immediately follows newline without NUL");
    Require(FakeSteamUser().initiations == 1, "first connection requests one ticket");
    if (sizeof(void*) == 8) {
        Require(FakeSteamUser().lastTicketBuffer > UINT32_MAX, "actual ticket storage above 4 GiB");
    }
    Require(FakeSteamUser().lastIP == LoopbackHostIP && FakeSteamUser().lastPort == FixtureServerPort,
        "SDK address arguments use host byte order");
    Require(FakeSteamUser().lastServer == cls.GameServerSteamID && FakeSteamUser().lastSecure,
        "server identity and secure policy reach SDK");
    const auto first = capturedPacket;
    CL_SendConnectPacket();
    Require(capturedPacket == first && FakeSteamUser().initiations == 1, "retry reuses current ticket");
    ++cls.GameServerSteamID;
    CL_SendConnectPacket();
    Require(FakeSteamUser().initiations == 2 && FakeSteamUser().terminations == 1,
        "changed server identity retires previous connection");
    TerminateFixtureConnection();
    Require(FakeSteamUser().terminations == 2, "explicit disconnect terminates SDK connection");
    FakeSteamUser().ticketSize = 0;
    capturedPacket.clear();
    CL_SendConnectPacket();
    Require(fixtureDisconnected && capturedPacket.empty(), "empty Steam ticket disconnects before transmission");
    for (const int invalidSize : {-1, 1025, INT_MAX, INT_MIN}) {
        TerminateFixtureConnection();
        FakeSteamUser().ticketSize = invalidSize;
        fixtureDisconnected = false;
        capturedPacket.clear();
        CL_SendConnectPacket();
        Require(fixtureDisconnected && capturedPacket.empty(), "invalid SDK ticket size cannot reach network");
        const int attempts = FakeSteamUser().initiations;
        FakeSteamUser().ticketSize = 128;
        fixtureDisconnected = false;
        CL_SendConnectPacket();
        Require(!fixtureDisconnected && !capturedPacket.empty(), "ticket generation recovers after failure");
        Require(FakeSteamUser().initiations == attempts + 1, "failed ticket is never reused from cache");
    }
    TerminateFixtureConnection();
    ResetFixture();
    SetFixtureEndpoint(PrivateVmHostIP, PrivateVmServerPort);
    cls.authprotocol = PROTOCOL_STEAM;
    cls.GameServerSteamID = 0x0110000100000001ULL;
    cls.isVAC2Secure = true;
    FakeSteamUser().ticketSize = 128;
    CL_SendConnectPacket();
    Require(FakeSteamUser().lastIP == PrivateVmHostIP && FakeSteamUser().lastPort == PrivateVmServerPort,
        "private VM peer uses the same actual SDK host-byte-order boundary");
    TerminateFixtureConnection();
    ResetFixture();
    cls.authprotocol = PROTOCOL_HASHEDCDKEY;
    capturedPacket.clear();
    CL_SendConnectPacket();
    capturedPacket.push_back(0);
    Require(std::strstr(reinterpret_cast<const char*>(capturedPacket.data()), "\\prot\\2\\raw\\f528764d") != nullptr,
        "legacy hashed-host connection mode preserved");
    Require(capturedPacket[capturedPacket.size() - 2] == '\n', "non-Steam envelope has no ticket suffix");
    TestClientMarkerRoom();
    TestClientWithoutServerForms();
    std::puts("actual_steam_connect_packet_passed=1");
}

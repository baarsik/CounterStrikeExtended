#include "production_boundary.h"
#include <climits>
#include <cstring>
#include <string>

namespace {
constexpr std::size_t LongestWithMarker = 248;

// Returns the player settings in the connection request for these settings.
std::string SentUserinfo(const std::string& userinfo) {
    constexpr char Before[] = "f528764d624db129b32c21fbca0cb8d6\" \"";
    ResetFixture();
    cls.authprotocol = PROTOCOL_HASHEDCDKEY;
    std::strcpy(cls.userinfo, userinfo.c_str());
    CL_SendConnectPacket();
    Require(userinfo == cls.userinfo, "the player settings stay unchanged");
    const std::string packet(capturedPacket.begin(), capturedPacket.end());
    const std::size_t begin = packet.find(Before);
    Require(begin != std::string::npos, "the request contains the player settings");
    const std::size_t first = begin + sizeof(Before) - 1;
    return packet.substr(first, packet.find('"', first) - first);
}

// Settings that the server needs, up to this length.
std::string NeededSettings(std::size_t length) {
    constexpr char Key[] = "\\name\\";
    return Key + std::string(length - (sizeof(Key) - 1), 'x');
}

void TestClientMarkerRoom() {
    const std::string longest = NeededSettings(LongestWithMarker);
    Require(SentUserinfo(longest) == longest + "\\*cse\\1", "the marker fills the last bytes");
    Require(fixtureConsole.empty(), "no message when the marker fits");
    const std::string tooLong = NeededSettings(LongestWithMarker + 1);
    Require(SentUserinfo(tooLong) == tooLong, "without room the settings are sent as they are");
    Require(fixtureConsole.find("No room in your player settings") == 0, "the player learns that there is no room");
}

// The largest settings that the server does not need make room for the marker.
void TestLeftOutSettings() {
    const std::string needed = NeededSettings(LongestWithMarker - 30);
    const std::string large = "\\large\\" + std::string(20, 'y');
    Require(SentUserinfo(needed + "\\small\\1" + large) == needed + "\\small\\1\\*cse\\1",
        "only the largest setting is left out");
    Require(fixtureConsole ==
            "Your player settings (setinfo) are too long. Left out for this connection: large.\n",
        "the player learns which setting is missing");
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
    TestLeftOutSettings();
    std::puts("actual_steam_connect_packet_passed=1");
}

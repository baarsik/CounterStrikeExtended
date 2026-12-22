#include "fakes.h"

#include "image_codec.h"
#include "external/steamworks/isteamgameserver.h"
#include "external/steamworks/steam_gameserver.h"

InterfaceReg* InterfaceReg::s_pInterfaceRegs = nullptr;

// The proxy runs without Steam and without banner images here.
S_API bool S_CALLTYPE SteamInternal_GameServer_Init(uint32, uint16, uint16, uint16, EServerMode, const char*) {
    return false;
}
S_API void S_CALLTYPE SteamGameServer_Shutdown() {}
S_API void S_CALLTYPE SteamGameServer_RunCallbacks() {}
S_API HSteamUser S_CALLTYPE SteamGameServer_GetHSteamUser() {
    return 0;
}
S_API void* S_CALLTYPE SteamInternal_FindOrCreateGameServerInterface(HSteamUser, const char*) {
    return nullptr;
}
S_API void* S_CALLTYPE SteamInternal_ContextInit(void*) {
    static void* noInterface = nullptr;
    return &noInterface;
}

namespace cse {
namespace image {

bool IsWebP(const void*, std::size_t) {
    return false;
}
bool HasWebPExtension(const char*) {
    return false;
}
std::string WebPPath(const char* path) {
    return std::string(path) + ".webp";
}
bool DecodeWebP(const void*, std::size_t, Image&, std::size_t) {
    return false;
}

}
}

NetAddress MakeAddress(unsigned char lastByte, unsigned short port) {
    NetAddress result;
    result.Clear();
    result.m_IP[0] = 192;
    result.m_IP[1] = 0;
    result.m_IP[2] = 2;
    result.m_IP[3] = lastByte;
    result.SetPort_(static_cast<short>(port));
    return result;
}

std::string Text(const Bytes& bytes) {
    return std::string(bytes.begin(), bytes.end());
}

ProxyFixture::ProxyFixture()
    : system(*new FakeSystem), network(*new FakeNetwork), server(*new FakeServer), world(*new FakeWorld),
      proxy(*new Proxy) {
    char empty[] = "";
    network.Init(&system, 1, empty);
    network.local = MakeAddress(1, 27020);
    server.Init(&system, 2, empty);
    server.address = MakeAddress(250, 27015);
    world.Init(&system, 3, empty);
    world.address = server.address;
    std::snprintf(world.serverInfo.map, sizeof(world.serverInfo.map), "de_dust2");
    std::snprintf(world.serverInfo.gamedir, sizeof(world.serverInfo.gamedir), "cstrike");
    system.modules["network001"] = &network;
    system.modules["server001"] = &server;
    system.modules["world001"] = &world;
    Require(proxy.Init(&system, 4, nullptr), "the real proxy initializes");
    proxy.m_FPS = 100.0f;
    proxy.RunFrame(system.time);
    proxy.m_FPS = 100.0f;
}

bool ProxyFixture::Receive(NetAddress from, const std::string& text) {
    BitBuffer stream(static_cast<unsigned int>(text.size()));
    stream.WriteBuf(text.data(), static_cast<int>(text.size()));
    stream.Reset();
    return proxy.ProcessConnectionlessMessage(&from, &stream);
}

std::string ProxyFixture::Challenge(NetAddress from) {
    auto& replies = network.socketObject.replies;
    Require(Receive(from, "getchallenge"), "getchallenge is answered");
    const std::string reply = Text(replies.back().bytes);
    replies.pop_back();
    Require(reply.compare(0, 10, "A00000000 ") == 0, "challenge reply header");
    return reply.substr(10, reply.find(' ', 10) - 10);
}

ProxyClient* ProxyFixture::AddClient(NetAddress from, const std::string& userinfo) {
    const std::string challenge = Challenge(from);
    Receive(from, "connect 48 " + challenge + " \"\\prot\\2\" \"" + userinfo + "\"");
    for (auto* client = static_cast<IClient*>(proxy.m_Clients.GetFirst()); client != nullptr;
        client = static_cast<IClient*>(proxy.m_Clients.GetNext())) {
        if (client->GetAddress()->Equal(&from)) {
            return static_cast<ProxyClient*>(client);
        }
    }
    Require(false, "the client connects");
    return nullptr;
}

void ProxyFixture::Command(ProxyClient* client, const std::string& text) {
    std::vector<char> line(text.begin(), text.end());
    line.push_back(0);
    client->ProcessStringCmd(line.data());
}

int main(int argc, char** argv) {
    Require(argc == 2, "one scenario per process");
    const std::string scenario = argv[1];
    const bool known = RunSocketScenario(scenario) || RunChannelScenario(scenario) || RunClientScenario(scenario)
        || RunProxyScenario(scenario) || RunTextScenario(scenario);
    Require(known, "known scenario");
    std::printf("PASS %s\n", scenario.c_str());
    return EXIT_SUCCESS;
}

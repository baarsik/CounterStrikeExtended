#pragma once

#include <algorithm>
#include <array>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <map>
#include <memory>
#include <random>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "../hltv_socket/syscalls.h"
#undef socket
#undef recvfrom
#undef sendto
#undef setsockopt
#undef bind
#undef shutdown
#undef perror
#undef gethostname
#undef gethostbyname
#undef ioctl
#undef close
#undef ioctlsocket
#undef closesocket
#undef WSAStartup
#undef WSACleanup

// Test observation access only; every class, field and method below is the production one.
#define private public
#define protected public
#include "HLTV/Core/Network.h"
#include "HLTV/Core/NetSocket.h"
#include "HLTV/Proxy/Proxy.h"
#include "HLTV/Proxy/ProxyClient.h"
#include "HLTV/Director/Director.h"
#undef protected
#undef private
#include "HLTV/common/DirectorCmd.h"
#include "HLTV/common/INetSocket.h"
#include "HLTV/common/INetwork.h"
#include "HLTV/common/IServer.h"
#include "HLTV/common/IWorld.h"
#include "HLTV/common/InfoString.h"
#include "HLTV/common/NetPacket.h"
#include "HLTV/common/common.h"
#include "HLTV/common/munge.h"
#include "common/IBaseSystem.h"
#include "common/entity_state.h"

inline void Require(bool condition, const char* message) {
    if (!condition) {
        std::fprintf(stderr, "FAIL %s\n", message);
        std::exit(EXIT_FAILURE);
    }
}

using Bytes = std::vector<unsigned char>;

inline std::string Format(const char* format, va_list arguments) {
    char text[8192];
    std::vsnprintf(text, sizeof(text), format, arguments);
    return text;
}

// Records everything the production modules ask of the hosting system.
class FakeSystem : public IBaseSystem, public BaseSystemModule {
public:
    void* QueryInterface(const char* name) override {
        return BaseSystemModule::QueryInterface(name);
    }
    double GetTime() override {
        return time;
    }
    unsigned int GetTick() override {
        return 0;
    }
    void SetFPS(float) override {}
    void Printf(char* format, ...) override {
        va_list arguments;
        va_start(arguments, format);
        printed.push_back(Format(format, arguments));
        va_end(arguments);
        if (redirect != nullptr) {
            std::snprintf(redirect, static_cast<std::size_t>(redirectSize), "%s", printed.back().c_str());
        }
    }
    void DPrintf(char* format, ...) override {
        va_list arguments;
        va_start(arguments, format);
        debug.push_back(Format(format, arguments));
        va_end(arguments);
    }
    void RedirectOutput(char* buffer, int maxSize) override {
        redirect = buffer;
        redirectSize = maxSize;
        if (redirect != nullptr) {
            redirect[0] = 0;
        }
    }
    IFileSystem* GetFileSystem() override {
        return nullptr;
    }
    unsigned char* LoadFile(const char* name, int* length) override {
        const auto file = files.find(name);
        if (file == files.end()) {
            return nullptr;
        }
        *length = static_cast<int>(file->second.size());
        auto* data = static_cast<unsigned char*>(std::malloc(file->second.size()));
        std::memcpy(data, file->second.data(), file->second.size());
        return data;
    }
    void FreeFile(unsigned char* buffer) override {
        std::free(buffer);
    }
    void SetTitle(char*) override {}
    void SetStatusLine(char*) override {}
    void ShowConsole(bool) override {}
    void LogConsole(char*) override {}
    bool InitVGUI(IVGuiModule*) override {
        return false;
    }
#ifdef _WIN32
    void* GetPanel() override {
        return nullptr;
    }
#endif
    bool RegisterCommand(char*, ISystemModule*, int) override {
        return true;
    }
    void GetCommandMatches(char*, ObjectList*) override {}
    void ExecuteString(char* commands) override {
        executed.push_back(commands);
        Printf(const_cast<char*>("done %s"), commands);
    }
    void ExecuteFile(char*) override {}
    void Errorf(char* format, ...) override {
        va_list arguments;
        va_start(arguments, format);
        errors.push_back(Format(format, arguments));
        va_end(arguments);
    }
    char* CheckParam(char*) override {
        return nullptr;
    }
    bool AddModule(ISystemModule* module, char* name) override {
        return module->Init(this, ++nextSerial, name);
    }
    ISystemModule* GetModule(char* interfaceName, char* libraryName, char*) override {
        requestedLibraries.push_back(libraryName ? libraryName : "");
        const auto module = modules.find(interfaceName);
        return module == modules.end() ? nullptr : module->second;
    }
    bool RemoveModule(ISystemModule* module) override {
        module->ShutDown();
        return true;
    }
    void Stop() override {}
    char* COM_GetBaseDir() override {
        return const_cast<char*>(".");
    }

    double time = 100.0;
    int nextSerial = 1;
    char* redirect = nullptr;
    int redirectSize = 0;
    std::vector<std::string> printed;
    std::vector<std::string> debug;
    std::vector<std::string> errors;
    std::vector<std::string> executed;
    std::vector<std::string> requestedLibraries;
    std::map<std::string, ISystemModule*> modules;
    std::map<std::string, Bytes> files;
};

struct SentPacket {
    std::string to;
    Bytes bytes;
};

class FakeNetwork;

class FakeSocket : public INetSocket {
public:
    NetPacket* ReceivePacket() override {
        if (incoming.empty()) {
            return nullptr;
        }
        NetPacket* packet = incoming.front();
        incoming.pop_front();
        return packet;
    }
    void FreePacket(NetPacket* packet) override {
        delete packet;
    }
    bool SendPacket(NetPacket*) override {
        return false;
    }
    bool SendPacket(NetAddress* to, const void* data, int length) override {
        const auto* first = static_cast<const unsigned char*>(data);
        sent.push_back({to->ToString(), Bytes(first, first + length)});
        return true;
    }
    void AddPacket(NetPacket*) override {}
    bool AddChannel(INetChannel*) override {
        return true;
    }
    bool RemoveChannel(INetChannel*) override {
        return true;
    }
    INetwork* GetNetwork() override {
        return network;
    }
    void OutOfBandPrintf(NetAddress* to, const char* format, ...) override {
        va_list arguments;
        va_start(arguments, format);
        const std::string text = Format(format, arguments);
        va_end(arguments);
        replies.push_back({to->ToString(), Bytes(text.begin(), text.end())});
    }
    void Flush() override {}
    void GetFlowStats(float*, float*) override {}
    bool LeaveGroup(NetAddress*) override {
        return false;
    }
    bool JoinGroup(NetAddress*) override {
        return false;
    }
    void Close() override {}
    int GetPort() override {
        return 27020;
    }

    INetwork* network = nullptr;
    std::deque<NetPacket*> incoming;
    std::vector<SentPacket> sent;
    std::vector<SentPacket> replies;
};

class FakeNetwork : public INetwork, public BaseSystemModule {
public:
    void* QueryInterface(const char* name) override {
        if (cse::modules::Is(name, cse::modules::NetworkName)) {
            return static_cast<INetwork*>(this);
        }
        return BaseSystemModule::QueryInterface(name);
    }
    INetSocket* CreateSocket(int, bool, bool) override {
        socketObject.network = this;
        return &socketObject;
    }
    bool RemoveSocket(INetSocket*) override {
        return true;
    }
    NetAddress* GetLocalAddress() override {
        return &local;
    }
    bool ResolveAddress(char*, NetAddress*) override {
        return false;
    }
    void GetFlowStats(float* in, float* out) override {
        *in = 0.0f;
        *out = 0.0f;
    }
    int GetLastErrorCode() override {
        return 0;
    }
    char* GetErrorText(int) override {
        return const_cast<char*>("");
    }

    FakeSocket socketObject;
    NetAddress local;
};

class FakeServer : public IServer, public BaseSystemModule {
public:
    void* QueryInterface(const char* name) override {
        if (cse::modules::Is(name, cse::modules::ServerName)) {
            return static_cast<IServer*>(this);
        }
        return BaseSystemModule::QueryInterface(name);
    }
    bool Connect(IWorld*, NetAddress*, INetSocket*) override {
        return false;
    }
    bool LoadDemo(IWorld*, char*, bool, bool) override {
        return false;
    }
    void Reconnect() override {}
    void Disconnect() override {}
    void Retry() override {}
    void StopRetry() override {}
    void SendStringCommand(char*) override {}
    void SendHLTVCommand(BitBuffer*) override {}
    bool IsConnected() override {
        return true;
    }
    bool IsDemoFile() override {
        return false;
    }
    bool IsGameServer() override {
        return true;
    }
    bool IsRelayProxy() override {
        return false;
    }
    bool IsVoiceBlocking() override {
        return false;
    }
    void SetProxy(IProxy*) override {}
    void SetDirector(IDirector*) override {}
    void SetPlayerName(char*) override {}
    void SetDelayReconnect(bool) override {}
    void SetAutoRetry(bool) override {}
    void SetVoiceBlocking(bool) override {}
    void SetRate(int) override {}
    void SetUpdateRate(int) override {}
    void SetUserInfo(char*, char*) override {}
    bool SetProtocol(int) override {
        return true;
    }
    void SetGameDirectory(const char*, const char*) override {}
    int GetRate() override {
        return 20000;
    }
    int GetUpdateRate() override {
        return 20;
    }
    InfoString* GetServerInfoString() override {
        return nullptr;
    }
    char* GetPlayerName() override {
        return const_cast<char*>("HLTV Proxy");
    }
    float GetTime() override {
        return 0.0f;
    }
    IWorld* GetWorld() override {
        return nullptr;
    }
    char* GetDemoFileName() override {
        return const_cast<char*>("");
    }
    NetAddress* GetAddress() override {
        return &address;
    }
    char* GetHostName() override {
        return const_cast<char*>("server");
    }
    bool GetAutoRetry() override {
        return false;
    }
    float GetPacketLoss() override {
        return 0.0f;
    }
    int GetProtocol() override {
        return PROTOCOL_VERSION;
    }

    NetAddress address;
};

class FakeWorld : public IWorld, public BaseSystemModule {
public:
    FakeWorld() : serverInfoString(256) {}
    void* QueryInterface(const char* name) override {
        if (cse::modules::Is(name, cse::modules::WorldName)) {
            return static_cast<IWorld*>(this);
        }
        return BaseSystemModule::QueryInterface(name);
    }
    double GetTime() override {
        return 60.0;
    }
    NetAddress* GetGameServerAddress() override {
        return &address;
    }
    char* GetLevelName() override {
        return &level[0];
    }
    char* GetGameDir() override {
        return &gameDirectory[0];
    }
    frame_t* GetFrameByTime(double) override {
        return nullptr;
    }
    frame_t* GetFrameBySeqNr(unsigned int) override {
        return nullptr;
    }
    frame_t* GetLastFrame() override {
        return nullptr;
    }
    frame_t* GetFirstFrame() override {
        return nullptr;
    }
    int GetServerCount() override {
        return 7;
    }
    int GetSlotNumber() override {
        return slot;
    }
    int GetMaxClients() override {
        return maxClients;
    }
    int GetNumPlayers() override {
        return 0;
    }
    IBSPModel* GetWorldModel() override {
        return worldModel;
    }
    InfoString* GetServerInfoString() override {
        return &serverInfoString;
    }
    bool GetPlayerInfoString(int, InfoString*) override {
        return false;
    }
    UserMsg* GetUserMsg(int) override {
        return nullptr;
    }
    char* GetHostName() override {
        return const_cast<char*>("Host");
    }
    serverinfo_t* GetServerInfo() override {
        return &serverInfo;
    }
    bool IsPlayerIndex(int) override {
        return false;
    }
    bool IsVoiceEnabled() override {
        return true;
    }
    bool IsActive() override {
        return active;
    }
    bool IsPaused() override {
        return false;
    }
    bool IsComplete() override {
        return false;
    }
    bool IsHLTV() override {
        return true;
    }
    void Reset() override {}
    void SetServerInfo(int, unsigned int, unsigned char*, int, int, int, char*, char*, char*) override {}
    void SetServerInfoString(char*) override {}
    void SetServerInfo(serverinfo_t*) override {}
    void UpdateServerInfo() override {}
    void SetPaused(bool) override {}
    void SetTime(double) override {}
    void SetBufferSize(float) override {}
    void SetVoiceEnabled(bool) override {}
    void SetMoveVars(movevars_t*) override {}
    void SetCDInfo(int, int) override {}
    void SetHLTV(bool) override {}
    void SetExtraInfo(char*, int) override {}
    void SetViewEntity(int) override {}
    void SetGameServerAddress(NetAddress*) override {}
    void SetHostName(char*) override {}
    void NewGame(int) override {}
    void FinishGame() override {}
    bool SaveAsDemo(char*, IDirector*) override {
        return false;
    }
    void StopGame() override {}
    int FindUserMsgByName(char*) override {
        return 77;
    }
    void ParseDeltaDescription(BitBuffer*) override {}
    void ParseBaseline(BitBuffer*) override {}
    void ParseEvent(BitBuffer*) override {}
    void ParseClientData(BitBuffer*, unsigned int, BitBuffer*, clientdata_t*) override {}
    bool GetUncompressedFrame(unsigned int, frame_t*) override {
        return false;
    }
    bool UncompressEntitiesFromStream(frame_t*, BitBuffer*) override {
        return false;
    }
    bool UncompressEntitiesFromStream(frame_t*, BitBuffer*, unsigned int) override {
        return false;
    }
    bool GetClientData(unsigned int, clientdata_t*) override {
        return false;
    }
    bool GetClientData(frame_t*, clientdata_t*) override {
        return false;
    }
    int AddFrame(frame_t*) override {
        return 0;
    }
    bool AddResource(resource_t*) override {
        return true;
    }
    void AddLightStyle(int, char*) override {}
    bool AddSignonData(unsigned char, unsigned char*, int) override {
        return true;
    }
    bool AddUserMessage(int, int, char*) override {
        return true;
    }
    void AddBaselineEntity(int, entity_state_t*) override {}
    void AddInstancedBaselineEntity(int, entity_state_t*) override {}
    void UpdatePlayer(int, int, char*, char*) override {}
    void WriteFrame(frame_t*, unsigned int, BitBuffer*, BitBuffer*, unsigned int, unsigned int, bool) override {}
    void WriteNewData(BitBuffer* stream) override {
        ++newDataRequests;
        WritePayload(stream);
    }
    void WriteClientUpdate(BitBuffer* stream, int) override {
        stream->WriteLong(0);
    }
    void WriteMovevars(BitBuffer*) override {}
    void WriteSigonData(BitBuffer* stream) override {
        ++signonRequests;
        WritePayload(stream);
    }
    void WriteLightStyles(BitBuffer*) override {}
    int RemoveFrames(unsigned int, unsigned int) override {
        return 0;
    }
    int DuplicateFrames(unsigned int, unsigned int) override {
        return 0;
    }
    int MoveFrames(unsigned int, unsigned int, double) override {
        return 0;
    }
    int RevertFrames(unsigned int, unsigned int) override {
        return 0;
    }
    bool SetFeaturePolicy(const char*) override {
        return false;
    }

    void WritePayload(BitBuffer* stream) {
        constexpr int PayloadBytes = 20000;
        std::minstd_rand generator(1);
        for (int index = 0; index < PayloadBytes; ++index) {
            stream->WriteByte(static_cast<int>(generator() & 0xff));
        }
    }

    bool active = true;
    int slot = 0;
    int maxClients = 32;
    int newDataRequests = 0;
    int signonRequests = 0;
    IBSPModel* worldModel = nullptr;
    std::string level = "maps/de_dust2.bsp";
    std::string gameDirectory = "cstrike";
    serverinfo_t serverInfo = {};
    InfoString serverInfoString;
    NetAddress address;
};

NetAddress MakeAddress(unsigned char lastByte, unsigned short port = 27005);
std::string Text(const Bytes& bytes);

// A real proxy with all of its production modules, hosted by the fakes above.
struct ProxyFixture {
    ProxyFixture();

    // One out-of-band datagram, without its four marker bytes.
    bool Receive(NetAddress from, const std::string& text);
    // The challenge number the proxy sends to this address.
    std::string Challenge(NetAddress from);
    ProxyClient* AddClient(NetAddress from, const std::string& userinfo = "\\name\\viewer");
    void Command(ProxyClient* client, const std::string& text);

    // Deliberately leaked: these scenarios end with the process.
    FakeSystem& system;
    FakeNetwork& network;
    FakeServer& server;
    FakeWorld& world;
    Proxy& proxy;
};

bool RunSocketScenario(const std::string& scenario);
bool RunChannelScenario(const std::string& scenario);
bool RunClientScenario(const std::string& scenario);
bool RunProxyScenario(const std::string& scenario);
bool RunTextScenario(const std::string& scenario);

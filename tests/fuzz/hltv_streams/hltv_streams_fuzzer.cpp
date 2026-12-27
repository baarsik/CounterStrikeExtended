// Gives the core of the HLTV proxy any bytes as a demo file, as the packets of a game server or another proxy, or as a
// map, and then does with the result what the proxy does for its director, its viewers and its recordings.
#include "fuzz_system.h"
#include "world_caches.h"

#include "Director.h"
#include "HLTV/Core/Server.h"
#include "HLTV/common/INetSocket.h"
#include "HLTV/common/INetwork.h"
#include "HLTV/common/IProxy.h"
#include "HLTV/common/munge.h"

#include <algorithm>
#include <memory>

namespace {
constexpr double FrameTime = 0.05;
constexpr int StreamBytes = 65536;
constexpr int MaximumPlaybackFrames = 200; // The server module reads up to 33 packets in each.
constexpr unsigned int MaximumViewedFrames = 100;

// The first byte of an input.
constexpr int KindMask = 3;
constexpr int DemoKind = 0;
constexpr int LiveKind = 1;
constexpr int ForceHltvOption = 4;
constexpr int NoDirectorOption = 8;

// Live inputs hold records: type, 16-bit length, data.
constexpr std::size_t RecordHeaderBytes = 3;
constexpr int RecordMask = 7;
constexpr int ReliableRecord = 8;
enum RecordType { MessageRecord, PacketRecord, TextRecord, WaitRecord, MapRecord };

constexpr std::uint32_t ReliablePacket = 1u << 31;
constexpr std::uint32_t PacketWithoutConnection = 0xFFFFFFFFu;
constexpr std::size_t PacketHeaderBytes = 8;
constexpr std::size_t MaximumPacketBytes = 4009; // What the socket accepts.
constexpr const char* MapName = "maps/de_test.bsp";

volatile unsigned readBytes = 0;

void ReadAll(const unsigned char* data, int size) {
    unsigned sum = 0;
    for (int i = 0; i < size; ++i) {
        sum += data[i];
    }
    readBytes = readBytes + sum;
}

class FuzzNetwork : public INetwork, public INetSocket, public BaseSystemModule {
public:
    INetChannel* channel = nullptr;
    NetAddress local;

    void* QueryInterface(const char* name) override { return BaseSystemModule::QueryInterface(name); }
    INetSocket* CreateSocket(int, bool, bool) override { return this; }
    bool RemoveSocket(INetSocket*) override { return true; }
    NetAddress* GetLocalAddress() override { return &local; }
    bool ResolveAddress(char* text, NetAddress* address) override {
        address->Clear();
        if (text == nullptr || text[0] == 0) {
            return false;
        }
        std::memset(address->m_IP, 10, sizeof(address->m_IP));
        address->SetPort_(27015);
        return true;
    }
    int GetLastErrorCode() override { return 0; }
    char* GetErrorText(int) override { return const_cast<char*>(""); }

    NetPacket* ReceivePacket() override { return nullptr; }
    void FreePacket(NetPacket*) override {}
    bool SendPacket(NetPacket*) override { return true; }
    bool SendPacket(NetAddress*, const void* data, int length) override {
        ReadAll(static_cast<const unsigned char*>(data), length);
        return true;
    }
    void AddPacket(NetPacket*) override {}
    bool AddChannel(INetChannel* added) override {
        channel = added;
        return true;
    }
    bool RemoveChannel(INetChannel* removed) override {
        if (channel == removed) {
            channel = nullptr;
        }
        return true;
    }
    INetwork* GetNetwork() override { return this; }
    void OutOfBandPrintf(NetAddress*, const char*, ...) override {}
    void Flush() override {}
    void GetFlowStats(float* in, float* out) override {
        *in = 0.0f;
        *out = 0.0f;
    }
    bool LeaveGroup(NetAddress*) override { return false; }
    bool JoinGroup(NetAddress*) override { return false; }
    void Close() override {}
    int GetPort() override { return 27020; }
};

// Starts the director with each game, as the proxy does.
class FuzzProxy : public IProxy, public BaseSystemModule {
public:
    World* world = nullptr;
    Server* server = nullptr;
    Director* director = nullptr;

    void ReceiveSignal(ISystemModule* module, unsigned int signal, void*) override {
        constexpr unsigned int WorldNewGame = 2;
        if (director != nullptr && module == static_cast<ISystemModule*>(world) && signal == WorldNewGame) {
            director->NewGame(world, this);
            server->SetDirector(director);
        }
    }
    void Broadcast(unsigned char* data, int length, int, bool) override { ReadAll(data, length); }
    void ParseStatusMsg(BitBuffer* stream) override { stream->SkipBytes(10); }
    double GetSpectatorTime() override { return world->GetTime(); }

    void* QueryInterface(const char* name) override { return BaseSystemModule::QueryInterface(name); }
    void Reset() override {}
    void IncreaseCheering(int) override {}
    void ParseStatusReport(NetAddress*, BitBuffer*) override {}
    bool ProcessConnectionlessMessage(NetAddress*, BitBuffer*) override { return false; }
    void ChatCommentator(char*, char*) override {}
    void ChatSpectator(char*, char*) override {}
    void CountLocalClients(int&, int&) override {}
    resource_s* AddResource(char*, int, char*) override { return nullptr; }
    bool IsLanOnly() override { return true; }
    bool IsMaster() override { return true; }
    bool IsActive() override { return true; }
    bool IsPublicGame() override { return false; }
    bool IsPasswordProtected() override { return false; }
    bool IsStressed() override { return false; }
    void SetDelay(float) override {}
    void SetClientTime(double, bool) override {}
    void SetClientTimeScale(float) override {}
    void SetMaxRate(int) override {}
    void SetMaxLoss(float) override {}
    void SetMaxUpdateRate(int) override {}
    bool SetMaxClients(int) override { return true; }
    void SetRegion(unsigned char) override {}
    float GetDelay() override { return 10.0f; }
    double GetProxyTime() override { return 0.0; }
    int GetMaxClients() override { return 0; }
    IWorld* GetWorld() override { return world; }
    IServer* GetServer() override { return server; }
    IDirector* GetDirector() override { return nullptr; }
    INetSocket* GetSocket() override { return nullptr; }
    int GetChatMode() override { return 0; }
    void GetStatistics(int&, int&, int&) override {}
    int GetMaxRate() override { return 0; }
    int GetMaxUpdateRate() override { return 0; }
    resource_s* GetResource(char*) override { return nullptr; }
    int GetDispatchMode() override { return 0; }
    unsigned char GetRegion() override { return 0; }
    IObjectContainer* GetClients() override { return nullptr; }
    bool WriteSignonData(int, BitBuffer*) override { return false; }
};

class Session {
public:
    FuzzSystem system;
    FuzzNetwork network;
    FuzzProxy proxy;
    Director director;
    World world;
    Server server;

    explicit Session(bool useDirector) {
        constexpr float BufferSeconds = 10.0f;
        proxy.Init(&system, 1, const_cast<char*>("proxy"));
        Require(world.Init(&system, 2, const_cast<char*>("world")), "World did not start");
        Require(server.Init(&system, 3, const_cast<char*>("server")), "Server did not start");
        Require(director.Init(&system, 4, const_cast<char*>("director")), "Director did not start");
        proxy.world = &world;
        proxy.server = &server;
        proxy.director = useDirector ? &director : nullptr;
        world.RegisterListener(&proxy);
        world.SetBufferSize(BufferSeconds);
        server.SetProxy(&proxy);
    }
    ~Session() {
        server.ShutDown();
        director.ShutDown();
        AlignCaches(world);
        world.ShutDown();
        proxy.ShutDown();
    }

    void RunFrame() {
        system.time += FrameTime;
        server.RunFrame(system.time);
        director.RunFrame(system.time);
    }

    void PlayDemo(const char* name, bool forceHltv) {
        if (!server.LoadDemo(&world, const_cast<char*>(name), forceHltv, false)) {
            return;
        }
        for (int i = 0; i < MaximumPlaybackFrames && server.IsConnected(); ++i) {
            RunFrame();
        }
    }

    void Deliver(Bytes packet) {
        if (network.channel != nullptr && packet.size() <= MaximumPacketBytes) {
            network.channel->ProcessIncoming(packet.data(), static_cast<int>(packet.size()));
        }
        RunFrame();
    }

    void DeliverText(const Bytes& text) {
        Deliver(Writer().Long(PacketWithoutConnection).Raw(text).Byte(0).bytes);
    }

    // The bytes are the packet before the server scrambles it.
    void DeliverPacket(Bytes packet) {
        if (packet.size() > PacketHeaderBytes) {
            COM_Munge2(packet.data() + PacketHeaderBytes, static_cast<int>(packet.size() - PacketHeaderBytes),
                packet[0]);
        }
        Deliver(std::move(packet));
    }

    void DeliverMessage(const Bytes& message, bool reliable) {
        const auto sequence = static_cast<std::uint32_t>(server.serverChannel.incoming_sequence + 1);
        const auto acknowledged = static_cast<std::uint32_t>(server.serverChannel.outgoing_sequence - 1);
        DeliverPacket(Writer().Long(sequence | (reliable ? ReliablePacket : 0)).Long(acknowledged).Raw(message).bytes);
    }

    void Connect() {
        const std::string challenge = "A00000000 1234 2\n";
        NetAddress address;
        network.ResolveAddress(const_cast<char*>("server"), &address);
        server.Connect(&world, &address, &network);
        RunFrame();
        DeliverText(Bytes(challenge.begin(), challenge.end()));
        DeliverText({'B'});
    }

    void PlayRecords(const unsigned char* data, std::size_t size) {
        constexpr double SecondsPerByte = 0.5;
        Connect();
        while (size >= RecordHeaderBytes) {
            const int type = data[0];
            const std::size_t length = std::min<std::size_t>(data[1] | data[2] << 8, size - RecordHeaderBytes);
            data += RecordHeaderBytes;
            size -= RecordHeaderBytes;
            const Bytes record(data, data + length);
            switch (type & RecordMask) {
            case MessageRecord:
                DeliverMessage(record, (type & ReliableRecord) != 0);
                break;
            case PacketRecord:
                DeliverPacket(record);
                break;
            case TextRecord:
                DeliverText(record);
                break;
            case WaitRecord:
                system.time += static_cast<double>(length) * SecondsPerByte;
                RunFrame();
                break;
            case MapRecord:
                system.fileSystem.files[MapName] = record;
                break;
            default:
                break;
            }
            data += length;
            size -= length;
        }
    }

    // Everything new and running viewers receive, and the console commands that describe the game.
    void ServeViewers() {
        BitBuffer stream(StreamBytes);
        world.WriteNewData(&stream);
        world.WriteSigonData(&stream);
        for (int client = 0; client < world.GetMaxClients(); ++client) {
            InfoString info(256);
            world.WriteClientUpdate(&stream, client);
            if (world.GetPlayerInfoString(client, &info)) {
                info.ValueForKey("name");
            }
        }
        world.WriteLightStyles(&stream);
        ReadAll(stream.data, stream.CurrentSize());

        unsigned int previous = 0;
        frame_t* frame = world.GetFirstFrame();
        for (unsigned int i = 0; frame != nullptr && i < MaximumViewedFrames; ++i) {
            BitBuffer full(StreamBytes);
            world.WriteFrame(frame, frame->seqnr - 1, &full, &full, 0, 0, true);
            ReadAll(full.data, full.CurrentSize());
            if (previous != 0) {
                BitBuffer reliable(StreamBytes);
                BitBuffer unreliable(StreamBytes);
                world.WriteFrame(frame, previous, &reliable, &unreliable, previous, previous, true);
                ReadAll(unreliable.data, unreliable.CurrentSize());
            }
            clientdata_t clientData{};
            world.GetClientData(frame, &clientData);
            world.GetFrameByTime(frame->time);
            previous = frame->seqnr;
            frame = world.GetFrameBySeqNr(previous + 1);
        }

        world.UpdateServerInfo();
        world.GetStatusLine();
        server.GetStatusLine();
        world.GetWorldModel();
    }
};

// The director only asks a map what can be seen from a place; nothing traces lines through it.
void LoadMap(const Bytes& file) {
    FuzzSystem system;
    system.fileSystem.files[MapName] = file;
    BSPModel model;
    model.Init(&system);
    if (model.Load(MapName, true)) {
        for (const float position : {50.0f, -50.0f, -500.0f}) {
            float point[3] = {position, position / 2.0f, 1.0f};
            float end[3] = {-position, 0.0f, -position};
            model.SetPVS(point);
            model.InPVS(point);
            model.InPVS(end);
        }
    }
    model.Clear();
}
} // namespace

extern "C" float LowestFloat(float low, float) {
    return low;
}

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) {
        return 0;
    }
    const int options = data[0];
    const int kind = options & KindMask;
    if (kind != DemoKind && kind != LiveKind) {
        LoadMap(Bytes(data + 1, data + size));
        return 0;
    }

    constexpr const char* PlayedDemo = "test.dem";
    constexpr const char* SavedDemo = "saved.dem";
    const auto session = std::make_unique<Session>((options & NoDirectorOption) == 0);
    if (kind == DemoKind) {
        session->system.fileSystem.files[PlayedDemo] = Bytes(data + 1, data + size);
        session->PlayDemo(PlayedDemo, (options & ForceHltvOption) != 0);
    } else {
        session->PlayRecords(data + 1, size - 1);
    }
    session->ServeViewers();
    // A recording of the game must play as well.
    if (session->world.SaveAsDemo(const_cast<char*>(SavedDemo), nullptr)) {
        session->PlayDemo(SavedDemo, false);
        session->ServeViewers();
    }
    return 0;
}

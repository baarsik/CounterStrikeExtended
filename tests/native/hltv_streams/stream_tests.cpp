// Runs recorded sessions through the production demo reader, server parser and world, both intact and damaged.
#include "harness.h"

#include "HLTV/Core/Server.h"
#include "HLTV/Core/World.h"
#include "HLTV/common/DirectorCmd.h"
#include "HLTV/common/IDirector.h"
#include "HLTV/common/InfoString.h"
#include "HLTV/Core/delta.h"
#include "common/entity_state.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <random>

extern const Scenario mapScenarios[];
int LoadMapFiles(int count, char** names);

namespace {
constexpr int EntityStateBytes = sizeof(entity_state_t);

class RecordingDirector : public IDirector, public BaseSystemModule {
public:
    std::vector<int> types;
    std::vector<std::string> descriptions;

    void NewGame(IWorld*, IProxy*) override {}
    char* GetModName() override { return const_cast<char*>("test"); }
    void WriteCommands(BitBuffer*, float, float) override {}
    int AddCommand(DirectorCmd* command) override {
        types.push_back(command->GetType());
        const char* text = command->ToString();
        descriptions.push_back(text != nullptr ? text : "");
        return 1;
    }
    bool RemoveCommand(int) override { return false; }
    DirectorCmd* GetLastCommand() override { return nullptr; }
    IObjectContainer* GetCommands() override { return nullptr; }
};

class Session {
public:
    TestSystem system;
    World world;
    Server server;

    Session() {
        Require(world.Init(&system, 1, const_cast<char*>("world")), "World did not start");
        Require(server.Init(&system, 2, const_cast<char*>("server")), "Server did not start");
    }
    ~Session() {
        server.ShutDown();
        world.ShutDown();
    }

    void Play(const char* name, bool forceHltv = false, bool continuous = false) {
        constexpr int MaximumFrames = 2000000;
        if (!server.LoadDemo(&world, const_cast<char*>(name), forceHltv, continuous)) {
            return;
        }
        for (int i = 0; i < MaximumFrames; ++i) {
            if (!server.IsConnected()) {
                return;
            }
            system.time += 0.01;
            server.RunFrame(system.time);
        }
        throw std::runtime_error("Playback did not end");
    }

    void PlayBytes(const Bytes& demo, bool forceHltv = false) {
        system.fileSystem.files["test.dem"] = demo;
        Play("test.dem", forceHltv);
    }

    void PlayMessages(const std::vector<Bytes>& messages, bool forceHltv = false) {
        DemoFileBuilder demo;
        float time = 1.0f;
        for (const Bytes& message : messages) {
            demo.Packet(time, message);
            time += 0.05f;
        }
        PlayBytes(demo.Finish(), forceHltv);
    }

    int Frames() {
        int count = 0;
        for (frame_t* frame = world.GetFirstFrame(); frame != nullptr;
             frame = world.GetFrameBySeqNr(frame->seqnr + 1)) {
            ++count;
        }
        return count;
    }

    void RequireAlive(const std::string& what) {
        Require(system.fatalErrors == 0, what + " stopped the whole program: " + system.printed);
    }
};

std::vector<Bytes> GoodSession() {
    return {Signon(), FullFrame(1.0f), DeltaFrame(1.1f, 2), DeltaFrame(1.2f, 3)};
}

// A session whose third packet is under test, followed by a good frame.
std::vector<Bytes> SessionWith(const Bytes& message) {
    return {Signon(), FullFrame(1.0f), message, FullFrame(1.2f)};
}

Bytes Concat(const Bytes& first, const Bytes& second) {
    Bytes result = first;
    result.insert(result.end(), second.begin(), second.end());
    return result;
}

void TestSession() {
    Session session;
    session.PlayMessages(GoodSession());
    session.RequireAlive("A good session");
    Require(session.Frames() == 3, "A good session lost frames: " + session.system.printed);
    Require(session.world.GetMaxClients() == 4 && session.world.GetSlotNumber() == 0, "Player counts changed");
    Require(std::string(session.world.GetGameDir()) == "cstrike", "Game directory changed");
    Require(session.world.GetUserMsg(SessionSayText)->iSize == -1, "User message was not registered");

    // Everything a viewer needs is written without an error.
    BitBuffer stream(65536);
    session.world.WriteNewData(&stream);
    session.world.WriteSigonData(&stream);
    Require(!stream.sizeError && stream.CurrentSize() > 0, "Signon data was not written");
    frame_t* frame = session.world.GetLastFrame();
    Require(frame->entitynum == SessionEntities, "Entity count changed");
    BitBuffer frameData(65536);
    session.world.WriteFrame(frame, frame->seqnr - 1, &frameData, &frameData, frame->seqnr - 1, 7, true);
    Require(!frameData.sizeError && frameData.CurrentSize() > 0, "Frame was not written");
    BitBuffer fullData(65536);
    session.world.WriteFrame(frame, frame->seqnr - 1, &fullData, &fullData, 0, 0, true);
    Require(!fullData.sizeError && fullData.CurrentSize() > frameData.CurrentSize(), "Full frame was not written");
}

void WriteEverything(Session& session) {
    BitBuffer stream(65536);
    session.world.WriteNewData(&stream);
    stream.Clear();
    session.world.WriteSigonData(&stream);
    for (int client = 0; client < session.world.GetMaxClients(); ++client) {
        session.world.WriteClientUpdate(&stream, client);
    }
    unsigned int delta = 0;
    for (frame_t* frame = session.world.GetFirstFrame(); frame != nullptr;
         frame = session.world.GetFrameBySeqNr(frame->seqnr + 1)) {
        stream.Clear();
        session.world.WriteFrame(frame, frame->seqnr - 1, &stream, &stream, delta, delta, true);
        delta = frame->seqnr;
    }
}

constexpr char Policy[] = "cse_features \"1,1!2\"\n";
constexpr char Serverinfo[] = "fullserverinfo \"\\hostname\\Test\"\n";

// The commands at the start of the two replies that a client gets while it joins.
struct JoinCommands {
    std::vector<std::string> beforeResources;
    std::vector<std::string> signon;
};

std::vector<std::string> FindCommands(BitBuffer& stream) {
    const std::string data(reinterpret_cast<const char*>(stream.data),
        static_cast<std::size_t>(stream.CurrentSize()));
    std::vector<std::string> commands;
    for (std::size_t at = 0; at < data.size(); ++at) {
        for (const char* name : {"\x09" "cse_features", "\x09" "fullserverinfo"}) {
            if (data.compare(at, std::strlen(name), name) == 0) {
                commands.emplace_back(data.c_str() + at + 1);
            }
        }
    }
    return commands;
}

JoinCommands CommandsOf(Session& session) {
    session.RequireAlive("A demo");
    BitBuffer first(65536);
    BitBuffer second(65536);
    session.world.WriteNewData(&first);
    session.world.WriteSigonData(&second);
    Require(!first.sizeError && !second.sizeError, "Signon data was not written");
    return {FindCommands(first), FindCommands(second)};
}

JoinCommands PlayCommands(const std::vector<std::string>& commands) {
    SessionOptions options;
    options.commands = commands;
    Session session;
    session.PlayMessages({Signon(options), FullFrame(1.0f)});
    return CommandsOf(session);
}

void TestFeaturePolicy() {
    using Commands = std::vector<std::string>;
    JoinCommands found = PlayCommands({Policy, Serverinfo});
    Require(found.beforeResources == Commands{Policy, Serverinfo} && found.signon.empty(),
        "The policy did not come before serverinfo");

    found = PlayCommands({Serverinfo});
    Require(found.beforeResources == Commands{Serverinfo} && found.signon.empty(), "A demo without a policy changed");

    // The client obeys the first one, so the order of the others is the recorded one.
    const std::string other = "cse_features \"1\"\n";
    found = PlayCommands({Policy, other, Serverinfo, other});
    Require(found.beforeResources == Commands{Policy, Serverinfo} && found.signon == Commands{other, other},
        "A repeated policy replaced the first one");

    // Viewers of a proxy get their policy in serverinfo. Nothing else may come before that.
    const std::string relayed = "fullserverinfo \"\\cse\\1,1\\proxy\\10.0.0.1:27015\"\n";
    found = PlayCommands({relayed, Policy});
    Require(found.beforeResources == Commands{relayed} && found.signon == Commands{Policy},
        "A policy came before the serverinfo of a proxy");

    // Too long for the command reader, then the longest one that it takes.
    constexpr std::size_t LongestCommand = 2046;
    const std::string longest = "cse_features " + std::string(LongestCommand - 13, '1');
    found = PlayCommands({longest + "1", Serverinfo});
    Require(found.beforeResources == Commands{Serverinfo} && found.signon.empty(), "An overlong policy was kept");
    found = PlayCommands({longest, Serverinfo});
    Require(found.beforeResources == Commands{longest, Serverinfo}, "The longest policy was lost");
}

void TestFeaturePolicyReset() {
    SessionOptions options;
    options.commands = {Policy, Serverinfo};
    Bytes demo;
    {
        DemoFileBuilder builder;
        builder.Packet(1.0f, Signon(options));
        builder.Packet(1.1f, FullFrame(1.0f));
        demo = builder.Finish();
    }
    Session session;
    session.PlayBytes(demo);
    Require(CommandsOf(session).beforeResources.size() == 2, "The policy was lost");
    session.PlayMessages(GoodSession());
    Require(CommandsOf(session).beforeResources.size() == 1, "A demo got the policy of the one before");

    // A policy from before serverinfo belongs to the map before.
    session.PlayMessages({Concat(StuffText(Policy), Signon()), FullFrame(1.0f)});
    const JoinCommands found = CommandsOf(session);
    Require(found.beforeResources.size() == 1 && found.signon.empty(), "A map got the policy of the one before");
}

// A proxy that broadcasts the demo of a player. Its viewers would take the policy for that of their own server, which
// can lock settings or make them leave.
void TestFeaturePolicyBroadcast() {
    SessionOptions options;
    options.commands = {Policy, Serverinfo};
    DemoFileBuilder builder;
    builder.Packet(0.1f, Signon(options));
    builder.Packet(0.2f, FullFrame(1.0f));
    Session session;
    session.system.fileSystem.files["test.dem"] = builder.Finish();
    session.Play("test.dem", true, true);
    const JoinCommands found = CommandsOf(session);
    Require(found.beforeResources == std::vector<std::string>{Serverinfo} &&
            found.signon == std::vector<std::string>{Policy}, "A proxy gave its viewers the policy of a demo");
}

// The policy must neither need room in the signon buffer nor take it from the others.
void TestFeaturePolicyFullSignon() {
    constexpr std::size_t SignonBytes = 32768;
    const std::string filler = "echo " + std::string(1900, 'x');
    SessionOptions options;
    for (std::size_t used = 0; used < SignonBytes + filler.size(); used += filler.size()) {
        options.commands.push_back(filler);
    }
    options.commands.push_back(Policy);
    options.commands.push_back(Serverinfo);
    Session session;
    session.PlayMessages({Signon(options), FullFrame(1.0f)});
    session.RequireAlive("A full signon buffer");
    BitBuffer stream(65536);
    session.world.WriteNewData(&stream);
    Require(!stream.sizeError && FindCommands(stream) == std::vector<std::string>{Policy, Serverinfo},
        "A full signon buffer lost the policy");
}

void TestSessionTruncated() {
    const std::vector<Bytes> good = GoodSession();
    for (std::size_t part = 0; part < 3; ++part) {
        for (std::size_t length = 0; length < good[part].size(); ++length) {
            std::vector<Bytes> messages = good;
            messages[part].resize(length);
            Session session;
            session.PlayMessages(messages);
            WriteEverything(session);
            session.RequireAlive("Part " + std::to_string(part) + " cut at " + std::to_string(length));
        }
    }
}

void PlayCorrupted(unsigned int seed, int rounds) {
    std::mt19937 random(seed);
    const std::vector<Bytes> good = GoodSession();
    for (int round = 0; round < rounds; ++round) {
        std::vector<Bytes> messages = good;
        const int changes = 1 + static_cast<int>(random() % 4);
        for (int i = 0; i < changes; ++i) {
            Bytes& message = messages[random() % 3];
            message[random() % message.size()] = static_cast<unsigned char>(random());
        }
        Session session;
        session.PlayMessages(messages, round % 4 == 0);
        WriteEverything(session);
        session.RequireAlive("Round " + std::to_string(round));
    }
}

void TestSessionCorrupt() {
    PlayCorrupted(20240611, 4000);
}

void TestSessionText() {
    Session session;
    Writer text;
    text.Byte(8).String("good \xC3\xA9 \x1b]0;title\x07 end");
    text.Raw(FullFrame(1.1f));
    session.PlayMessages(SessionWith(text.bytes));
    Require(session.system.printed.find('\x1b') == std::string::npos &&
            session.system.printed.find('\x07') == std::string::npos, "Terminal control codes were printed");
    Require(session.system.printed.find("good \xC3\xA9 ") != std::string::npos, "Text was lost");
    Require(session.Frames() == 3, "Text ended the packet");

    // The text of a message need not end with a terminator.
    Session open;
    Writer say;
    say.Raw(FullFrame(1.1f)).Byte(SessionSayText).Byte(4).Byte(1).Raw({'e', 'n', 'd'});
    open.PlayMessages(SessionWith(say.bytes));
    Require(open.system.printed.find("end\n") != std::string::npos, "Chat text was read past its message");
}

// Replaces the entity description and expects a refusal that leaves the session usable.
void RequireDescriptionRefused(const std::vector<DeltaField>& fields, int declaredCount, const char* what) {
    Session session;
    Writer description;
    WriteDeltaDescription(description, "entity_state_t", fields, declaredCount);
    session.PlayMessages({Concat(Signon(), description.bytes), FullFrame(1.0f), DeltaFrame(1.1f, 2)});
    WriteEverything(session);
    session.RequireAlive(what);
    Require(g_pentitydelta == nullptr, std::string(what) + " was accepted");
    Require(session.Frames() == 0, std::string(what) + " still produced frames");
}

void TestDeltaFieldCount() {
    const DeltaField field = {DeltaByte, "solid", offsetof(entity_state_t, solid), 1, 1};
    RequireDescriptionRefused(std::vector<DeltaField>(65, field), -1, "A 65th field");
    RequireDescriptionRefused({field}, 0xFFFF, "A field count beyond the data");

    // Two flag words hold 64 fields.
    Session session;
    Writer description;
    WriteDeltaDescription(description, "entity_state_t", std::vector<DeltaField>(64, field));
    session.PlayMessages({Concat(Signon(), description.bytes)});
    Require(session.system.printed.find("WARNING! World::ParseDeltaDescription") == std::string::npos,
        "64 fields were refused");
}

void TestDeltaFieldWidth() {
    RequireDescriptionRefused({{DeltaInteger, "modelindex", offsetof(entity_state_t, modelindex), 4, 33}}, -1,
        "A 33-bit field");
    RequireDescriptionRefused({{DeltaInteger, "modelindex", offsetof(entity_state_t, modelindex), 4, 255}}, -1,
        "A 255-bit field");
}

void TestDeltaFieldOffset() {
    RequireDescriptionRefused({{DeltaInteger, "beyond", EntityStateBytes, 4, 8}}, -1, "A field after the object");
    RequireDescriptionRefused({{DeltaInteger, "beyond", 0xFFFC, 4, 8}}, -1, "A field far after the object");
    RequireDescriptionRefused({{DeltaInteger, "partly", EntityStateBytes - 2, 4, 8}}, -1, "A field across the end");
}

void TestDeltaMissing() {
    // Frames and baselines without any description.
    Writer signon;
    signon.Raw(ServerInfo()).Raw(Baselines());
    Session baseline;
    baseline.PlayMessages({signon.bytes, FullFrame(1.0f)});
    WriteEverything(baseline);
    baseline.RequireAlive("Baselines without descriptions");

    Writer noBaseline;
    noBaseline.Raw(ServerInfo()).Byte(25).Byte(1);
    Session frames;
    frames.PlayMessages({noBaseline.bytes, FullFrame(1.0f), DeltaFrame(1.1f, 2), Bytes{3, 1, 0, 0, 0}});
    WriteEverything(frames);
    frames.RequireAlive("Frames without descriptions");
}

void TestEntityCount() {
    for (const int count : {-1, -32768, 1025, 32767}) {
        for (const int message : {40, 41}) {
            Session session;
            Writer packet;
            packet.Byte(7).Float(1.1f).Byte(message).Short(count).Byte(2).Fill(8, 0);
            session.PlayMessages(SessionWith(packet.bytes));
            session.RequireAlive("Entity count " + std::to_string(count));
            Require(session.Frames() >= 1, "The first frame was lost");
        }
    }
    // The count is the last thing in the packet.
    Session cut;
    cut.PlayMessages(SessionWith(Writer().Byte(7).Float(1.1f).Byte(41).Short(2).bytes));
    cut.RequireAlive("A delta frame without its sequence number");
}

void TestEntityNumber() {
    for (const int message : {40, 41}) {
        Session session;
        Writer packet;
        packet.Byte(7).Float(1.1f).Byte(message).Short(2);
        if (message == 41) {
            packet.Byte(2).Bits(0, 1).Bits(1, 1).Bits(2047, 11).Bits(0, 1);
        } else {
            packet.Bits(0, 1).Bits(1, 1).Bits(2047, 11).Bits(0, 1).Bits(0, 1);
        }
        packet.Bits(1, 3).Bits(1, 8).Bits(96, 16).Bits(0, 16).End();
        session.PlayMessages(SessionWith(packet.bytes));
        session.RequireAlive("Entity number 2047");
        Require(session.system.printed.find("bad entity number") != std::string::npos,
            "Entity number 2047 was accepted");
    }
}

void TestBaselineTruncated() {
    Writer signon;
    signon.Raw(ServerInfo()).Raw(Descriptions()).Byte(22).Bits(5, 11);
    Session session;
    session.PlayMessages({signon.bytes, FullFrame(1.0f)});
    session.RequireAlive("A baseline without an end");
}

void TestPingTruncated() {
    Session session;
    session.PlayMessages(SessionWith(Writer().Byte(17).Fill(3, 0xFF).bytes));
    session.RequireAlive("Pings without an end");
}

void TestRelayTruncated() {
    // Messages of a fixed size that the packet does not contain must not be relayed from the memory behind it.
    for (const int message : {5, 10, 18, 29, 38, 23, 53}) {
        Session session;
        Writer packet;
        packet.Raw(FullFrame(1.1f)).Byte(message).Byte(3);
        if (message == 53) {
            packet.Short(400);
        }
        session.PlayMessages(SessionWith(packet.bytes));
        session.RequireAlive("Short message " + std::to_string(message));
        for (frame_t* frame = session.world.GetFirstFrame(); frame != nullptr;
             frame = session.world.GetFrameBySeqNr(frame->seqnr + 1)) {
            Require(frame->reliableDataSize == 0 && frame->unreliableDataSize == 0 && frame->voiceDataSize == 0,
                "Short message " + std::to_string(message) + " was relayed");
        }
    }
}

void TestTempEntity() {
    constexpr int Implosion = 14;
    Session good;
    good.PlayMessages(SessionWith(Writer().Raw(FullFrame(1.1f)).Byte(23).Byte(Implosion).Fill(9, 1).bytes));
    Require(good.world.GetFrameBySeqNr(good.world.GetFirstFrame()->seqnr + 1)->unreliableDataSize == 11,
        "A temporary entity changed on its way");
    for (const int type : {32, 90, 128, 255}) {
        Session session;
        session.PlayMessages(SessionWith(Writer().Raw(FullFrame(1.1f)).Byte(23).Byte(type).Fill(30, 1).bytes));
        session.RequireAlive("Temporary entity " + std::to_string(type));
    }
    Session cut;
    cut.PlayMessages(SessionWith(Writer().Raw(FullFrame(1.1f)).Byte(23).bytes));
    cut.RequireAlive("A temporary entity without a type");
}

void TestServerClientCount() {
    for (const int clients : {0, 1, 32, 33, 255}) {
        for (const bool forceHltv : {false, true}) {
            SessionOptions options;
            options.maxClients = clients;
            options.playerNumber = clients;
            Session session;
            session.PlayMessages({Signon(options), FullFrame(1.0f), DeltaFrame(1.1f, 2)}, forceHltv);
            WriteEverything(session);
            Require(session.world.GetMaxClients() >= 1 && session.world.GetMaxClients() <= 32 &&
                    session.world.GetSlotNumber() >= 0 && session.world.GetSlotNumber() <= 31,
                "Client count " + std::to_string(clients) + " was kept");
            InfoString info;
            session.world.GetPlayerInfoString(session.world.GetSlotNumber(), &info);
            session.RequireAlive("Client count");
        }
    }
}

void TestServerGameDirectory() {
    const std::pair<const char*, const char*> cases[] = {{"cstrike", "cstrike"}, {"czero", "czero"},
        {"..\\..\\evil", "evil"}, {"\\\\host\\share", "share"}, {"/tmp/evil", "evil"}, {"c:evil", "evil"},
        {"..", "valve"}, {"a/..", "valve"}, {"", "valve"}, {"cstrike/", "valve"}};
    for (const auto& entry : cases) {
        SessionOptions options;
        options.gameDirectory = entry.first;
        Session session;
        session.PlayMessages({ServerInfo(options)});
        Require(std::string(session.world.GetGameDir()) == entry.second,
            std::string("Game directory ") + entry.first + " became " + session.world.GetGameDir());
    }
    SessionOptions options;
    options.gameDirectory = std::string(3000, 'a');
    Session session;
    session.PlayMessages({ServerInfo(options)});
    Require(std::string(session.world.GetGameDir()) == "valve", "A long game directory was kept");
}

void TestServerLevelName() {
    const std::vector<std::string> levels = {"", "maps/" + std::string(39, 'b'), std::string(3000, 'c')};
    for (const std::string& level : levels) {
        SessionOptions options;
        options.level = level;
        Session session;
        session.PlayMessages({Signon(options), FullFrame(1.0f)});
        session.world.UpdateServerInfo();
        session.RequireAlive("Level name");
        Require(std::strlen(session.world.GetServerInfo()->map) < sizeof(session.world.GetServerInfo()->map),
            "Map name has no terminator");
        session.world.SaveAsDemo(const_cast<char*>("saved.dem"), nullptr);
    }
}

void TestServerEventTime() {
    for (const float time : {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity()}) {
        Session session;
        session.PlayMessages({Signon(), FullFrame(1.0f), FullFrame(time), FullFrame(1.2f)});
        WriteEverything(session);
        Require(session.Frames() == 3, "A frame was lost");
        Require(std::isfinite(session.world.GetFirstFrame()->time) && std::isfinite(session.world.GetLastFrame()->time),
            "A frame has no usable time");
        Require(session.world.GetFrameByTime(1.0) != nullptr, "Frames cannot be found by time");
    }
}

void TestServerDirector() {
    RecordingDirector director;
    Session session;
    session.server.SetDirector(&director);
    Writer packet;
    packet.Raw(FullFrame(1.1f));
    // Event, an unknown type, a status that is cut short, text without a terminator and a good text.
    packet.Byte(51).Byte(9).Byte(2).Short(1).Short(2).Long(3);
    packet.Byte(51).Byte(3).Byte(200).Short(0);
    packet.Byte(51).Byte(3).Byte(8).Short(0);
    packet.Byte(51).Byte(3).Byte(10).Raw({'a', 'b'});
    packet.Byte(51).Byte(4).Byte(10).String("cd");
    packet.Byte(51).Byte(11).Byte(DRC_CMD_MAP).Short(1).Float(2.0f).Float(3.0f);
    packet.Byte(8).String("after");
    session.PlayMessages(SessionWith(packet.bytes));
    session.server.SetDirector(nullptr);
    session.RequireAlive("A director command");
    Require(session.system.printed.find(">after") != std::string::npos, "A command changed the rest of the packet");
    Require(director.types == std::vector<int>({DRC_CMD_EVENT, DRC_CMD_STUFFTEXT, DRC_CMD_MAP}), "Wrong commands were kept");
    Require(director.descriptions[0] == "EVENT 1 2 3" && director.descriptions[1] == "STUFFTEXT \"cd\"",
        "A command changed: " + director.descriptions[0] + ", " + director.descriptions[1]);
}

void TestUserMessageName() {
    // Sixteen characters fill the field; both lookups and a second registration must still find the message.
    char name[] = "SixteenCharsLong";
    static_assert(sizeof(name) == 17, "The name must fill the field");
    Session session;
    // The entry before it makes the bytes after the name field differ from zero.
    session.world.AddUserMessage(79, 1, const_cast<char*>("First"));
    Require(session.world.AddUserMessage(80, 3, name), "The message was not registered");
    Require(session.world.FindUserMsgByName(name) == 80, "The message was not found");
    Require(!session.world.AddUserMessage(81, 4, name) && session.world.FindUserMsgByName(name) == 81 &&
            session.world.GetUserMsg(81)->iSize == 4, "The message was registered twice");
    Require(session.world.FindUserMsgByName(const_cast<char*>("SixteenChars")) == 0, "A shorter name was found");
}

void TestUserMessageCount() {
    constexpr int Registrations = 2000;
    Session session;
    int accepted = 0;
    for (int i = 0; i < Registrations; ++i) {
        std::string name = "Message" + std::to_string(i);
        name.resize(17, '\0');
        accepted += session.world.AddUserMessage(i % 256, 1, name.data()) ? 1 : 0;
    }
    Require(accepted == 256, "User messages were stored: " + std::to_string(accepted));
}

void TestResourceCount() {
    constexpr int Registrations = 5000;
    Session session;
    int accepted = 0;
    for (int i = 0; i < Registrations; ++i) {
        resource_t resource{};
        std::snprintf(resource.szFileName, sizeof(resource.szFileName), "sound/%i.wav", i);
        accepted += session.world.AddResource(&resource) ? 1 : 0;
    }
    Require(accepted == 4095, "Resources were stored: " + std::to_string(accepted));

    // The proxy adds its own again each time that the server sends its serverinfo.
    Session again;
    for (int i = 0; i < Registrations; ++i) {
        resource_t resource{};
        std::snprintf(resource.szFileName, sizeof(resource.szFileName), "sound/%i.wav", i % 2);
        Require(again.world.AddResource(&resource), "a known resource was refused, so each one takes more room");
    }
}

Bytes GoodDemo() {
    DemoFileBuilder demo;
    demo.Packet(1.0f, Signon());
    demo.Packet(1.1f, FullFrame(1.0f));
    demo.Block(3, 1.1f, Bytes(64, 'c'));
    demo.Block(4, 1.1f, Bytes(32, 1));
    demo.Block(8, 1.1f, Writer().Long(1).Long(4).Raw({'a', 'b', 'c', 0}).Fill(16, 0).bytes);
    demo.Block(9, 1.1f, Writer().Long(5).Fill(5, 9).bytes);
    demo.Packet(1.2f, DeltaFrame(1.1f, 2));
    return demo.Finish();
}

void TestDemoTruncated() {
    const Bytes good = GoodDemo();
    {
        Session session;
        session.PlayBytes(good);
        Require(session.Frames() == 2, "A good demo lost frames");
        // Command, name length, name and the four values after it; then the client data block.
        constexpr unsigned int BlockBytes = (1 + 64) + (1 + 32) + (1 + 8 + 4 + 16) + (1 + 4 + 5);
        Require(session.world.GetLastFrame()->demoDataSize == BlockBytes, "Demo blocks changed: " +
            std::to_string(session.world.GetLastFrame()->demoDataSize));
    }
    // Every cut of the last frame, and a selection before it.
    for (std::size_t length = 0; length < good.size(); length += length < good.size() - 1100 ? 7 : 1) {
        Bytes cut = good;
        cut.resize(length);
        Session session;
        session.PlayBytes(cut);
        session.RequireAlive("A demo cut at " + std::to_string(length));
    }
}

void TestDemoBlockLength() {
    for (const std::uint32_t length : {0xFFFFFFFFu, 0x80000000u, 0x7FFFFFFFu, 0xFFFFFFF0u, 65537u, 70000u}) {
        for (const int command : {8, 9}) {
            DemoFileBuilder demo;
            demo.Packet(1.0f, Signon());
            Writer block;
            if (command == 8) {
                block.Long(1);
            }
            block.Long(length).Fill(140000, 0x41);
            demo.Block(command, 1.1f, block.bytes);
            Session session;
            session.PlayBytes(demo.Finish());
            session.RequireAlive("A block of " + std::to_string(length) + " bytes");
        }
    }
}

void TestDemoDirectory() {
    const Bytes good = GoodDemo();
    std::int32_t directory;
    std::memcpy(&directory, good.data() + 540, sizeof(directory));
    for (const std::int32_t count : {0, -1, 1, 1024, 1025, 0x7FFFFFFF}) {
        Bytes demo = good;
        std::memcpy(demo.data() + directory, &count, sizeof(count));
        Session session;
        session.PlayBytes(demo);
        session.RequireAlive("Directory count");
    }
    for (const std::int32_t offset : {-1, 0x7FFFFFFF, static_cast<std::int32_t>(good.size())}) {
        Bytes demo = good;
        std::memcpy(demo.data() + 540, &offset, sizeof(offset));
        Session session;
        session.PlayBytes(demo);
        session.RequireAlive("Directory offset");
        Require(session.Frames() == 2, "A demo without a directory lost frames");
    }
}

void DamageDemo(unsigned int seed, int rounds) {
    std::mt19937 random(seed);
    const Bytes good = GoodDemo();
    for (int round = 0; round < rounds; ++round) {
        Bytes demo = good;
        const int changes = 1 + static_cast<int>(random() % 6);
        for (int i = 0; i < changes; ++i) {
            demo[random() % demo.size()] = static_cast<unsigned char>(random());
        }
        Session session;
        session.PlayBytes(demo, round % 4 == 0);
        session.RequireAlive("Round " + std::to_string(round));
    }
}

void TestDemoCorrupt() {
    DamageDemo(5, 3000);
}

void TestDemoRecordName() {
    // The header fields hold 260 bytes; level names from a server can be longer than the map field elsewhere.
    SessionOptions options;
    options.level = std::string("maps/") + std::string(34, 'm');
    Session session;
    session.PlayMessages({Signon(options), FullFrame(1.0f), DeltaFrame(1.1f, 2)});
    Require(session.world.SaveAsDemo(const_cast<char*>("saved.dem"), nullptr), "The demo was not saved");
    const Bytes& saved = session.system.fileSystem.files["saved.dem"];
    Require(std::string(reinterpret_cast<const char*>(saved.data()) + 16) == std::string(34, 'm'),
        "The map name in the header changed");
    Require(std::string(reinterpret_cast<const char*>(saved.data()) + 276) == "cstrike", "The game directory changed");
    Session replay;
    replay.PlayBytes(Bytes(saved));
    Require(replay.Frames() == 2, "The saved demo lost frames: " + std::to_string(replay.Frames()));
}

const Scenario streamScenarios[] = {
    {"session", TestSession},
    {"session-truncated", TestSessionTruncated},
    {"session-corrupt", TestSessionCorrupt},
    {"session-text", TestSessionText},
    {"feature-policy", TestFeaturePolicy},
    {"feature-policy-reset", TestFeaturePolicyReset},
    {"feature-policy-broadcast", TestFeaturePolicyBroadcast},
    {"feature-policy-full-signon", TestFeaturePolicyFullSignon},
    {"delta-field-count", TestDeltaFieldCount},
    {"delta-field-width", TestDeltaFieldWidth},
    {"delta-field-offset", TestDeltaFieldOffset},
    {"delta-missing", TestDeltaMissing},
    {"entity-count", TestEntityCount},
    {"entity-number", TestEntityNumber},
    {"baseline-truncated", TestBaselineTruncated},
    {"ping-truncated", TestPingTruncated},
    {"relay-truncated", TestRelayTruncated},
    {"temp-entity", TestTempEntity},
    {"server-client-count", TestServerClientCount},
    {"server-game-directory", TestServerGameDirectory},
    {"server-level-name", TestServerLevelName},
    {"server-event-time", TestServerEventTime},
    {"server-director", TestServerDirector},
    {"user-message-name", TestUserMessageName},
    {"user-message-count", TestUserMessageCount},
    {"resource-count", TestResourceCount},
    {"demo-truncated", TestDemoTruncated},
    {"demo-corrupt", TestDemoCorrupt},
    {"demo-block-length", TestDemoBlockLength},
    {"demo-directory", TestDemoDirectory},
    {"demo-record-name", TestDemoRecordName},
    {nullptr, nullptr},
};
} // namespace

int main(int argc, char** argv) {
    // Compares two builds on real maps: hltv_stream_tests maps <file.bsp>...
    if (argc > 2 && std::strcmp(argv[1], "maps") == 0) {
        return LoadMapFiles(argc - 2, argv + 2);
    }
    // A longer search with other random damage: hltv_stream_tests search <seed> <rounds>
    if (argc == 4 && std::strcmp(argv[1], "search") == 0) {
        PlayCorrupted(static_cast<unsigned int>(std::atoi(argv[2])), std::atoi(argv[3]));
        DamageDemo(static_cast<unsigned int>(std::atoi(argv[2])), std::atoi(argv[3]));
        return 0;
    }
    if (argc != 2) {
        std::cerr << "Usage: hltv_stream_tests <scenario>\n";
        return 1;
    }
    const Scenario* const tables[] = {streamScenarios, mapScenarios, commonScenarios, nullptr};
    return RunScenarios(tables, argv[1]);
}

// Demo container and snapshot file checks on synthetic data.

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "demo/demo_file.h"
#include "demo/snapshot_file.h"

namespace {

using namespace cse::botbrain::demo;

int g_failures = 0;

void Check(bool condition, const char *expression, int line) {
    if (!condition) {
        std::fprintf(stderr, "demo_container_tests.cpp:%d: check failed: %s\n", line, expression);
        g_failures++;
    }
}

#define CHECK(expression) Check((expression), #expression, __LINE__)

constexpr std::int32_t DemoProtocol = 5;
constexpr std::int32_t NetProtocol = 48;
constexpr std::size_t NetchanInts = 7;
constexpr std::int32_t StartupSegment = 0;
constexpr std::int32_t NormalSegment = 1;

void PutBytes(std::vector<std::uint8_t> &out, const void *bytes, std::size_t count) {
    const auto *begin = static_cast<const std::uint8_t *>(bytes);
    out.insert(out.end(), begin, begin + count);
}

void PutS32(std::vector<std::uint8_t> &out, std::int32_t value) {
    PutBytes(out, &value, sizeof(value));
}

void PutF32(std::vector<std::uint8_t> &out, float value) {
    PutBytes(out, &value, sizeof(value));
}

void PutFrameHeader(std::vector<std::uint8_t> &out, FrameType type, float time, std::int32_t frameNumber) {
    out.push_back(static_cast<std::uint8_t>(type));
    PutF32(out, time);
    PutS32(out, frameNumber);
}

void PutMessageFrame(std::vector<std::uint8_t> &out, FrameType type, float time, std::int32_t sequence,
    const std::vector<std::uint8_t> &message) {
    PutFrameHeader(out, type, time, 0);
    cse::demo::LegacyDemoFrame info {};
    info.timestamp = time;
    info.cmd.msec = 10;
    info.cmd.buttons = 1;
    PutBytes(out, &info, sizeof(info));
    PutS32(out, sequence);
    for (std::size_t index = 1; index < NetchanInts; index++) {
        PutS32(out, 0);
    }

    PutS32(out, static_cast<std::int32_t>(message.size()));
    PutBytes(out, message.data(), message.size());
}

// A demo with a startup segment and a playback segment holding every frame type.
std::vector<std::uint8_t> BuildDemo() {
    std::vector<std::uint8_t> demo(sizeof(cse::demo::LegacyDemoHeader), 0);

    const std::size_t startupOffset = demo.size();
    PutMessageFrame(demo, FrameType::Startup, 0.0f, 1, { 7, 0, 0, 0, 0 });
    PutFrameHeader(demo, FrameType::Stop, 0.0f, 0);
    const std::size_t startupLength = demo.size() - startupOffset;

    const std::size_t normalOffset = demo.size();
    PutFrameHeader(demo, FrameType::JumpTime, 0.0f, 0);
    PutMessageFrame(demo, FrameType::Normal, 0.5f, 2, { 1, 1, 1 });
    PutFrameHeader(demo, FrameType::HudCommand, 0.5f, 0);
    demo.insert(demo.end(), 64, 0);
    PutFrameHeader(demo, FrameType::ClientData, 0.5f, 0);
    demo.insert(demo.end(), 32, 0);
    PutFrameHeader(demo, FrameType::Event, 0.5f, 0);
    demo.insert(demo.end(), 84, 0);
    PutFrameHeader(demo, FrameType::WeaponAnimation, 0.5f, 0);
    demo.insert(demo.end(), 8, 0);
    PutFrameHeader(demo, FrameType::Sound, 0.5f, 0);
    PutS32(demo, 0);
    PutS32(demo, 3);
    demo.insert(demo.end(), { 'a', 'b', 'c' });
    demo.insert(demo.end(), 16, 0);
    PutFrameHeader(demo, FrameType::ClientDllMessage, 0.5f, 0);
    PutS32(demo, 2);
    demo.insert(demo.end(), { 9, 9 });
    PutMessageFrame(demo, FrameType::Normal, 0.75f, 3, {});
    PutFrameHeader(demo, FrameType::Stop, 1.0f, 0);
    const std::size_t normalLength = demo.size() - normalOffset;

    const std::size_t directoryOffset = demo.size();
    PutS32(demo, 2);
    const std::size_t segments[][3] = {
        { static_cast<std::size_t>(StartupSegment), startupOffset, startupLength },
        { static_cast<std::size_t>(NormalSegment), normalOffset, normalLength },
    };
    for (const auto &segment : segments) {
        cse::demo::LegacyDemoEntry entry {};
        entry.nEntryType = static_cast<std::int32_t>(segment[0]);
        entry.nOffset = static_cast<std::int32_t>(segment[1]);
        entry.nFileLength = static_cast<std::int32_t>(segment[2]);
        PutBytes(demo, &entry, sizeof(entry));
    }

    cse::demo::LegacyDemoHeader header {};
    std::memcpy(header.szFileStamp, "HLDEMO", sizeof("HLDEMO"));
    header.nDemoProtocol = DemoProtocol;
    header.nNetProtocolVersion = NetProtocol;
    std::strcpy(header.szMapName, "de_test");
    std::strcpy(header.szDllDir, "cstrike");
    header.nDirectoryOffset = static_cast<std::int32_t>(directoryOffset);
    std::memcpy(demo.data(), &header, sizeof(header));
    return demo;
}

void TestDemoFrames() {
    DemoReader reader;
    std::string error;
    CHECK(reader.OpenMemory(BuildDemo(), error));
    CHECK(reader.Header().mapName == "de_test");
    CHECK(reader.Header().gameDirectory == "cstrike");
    CHECK(reader.Header().netProtocol == NetProtocol);

    const FrameType expected[] = {
        FrameType::Startup, FrameType::Stop, FrameType::JumpTime, FrameType::Normal, FrameType::HudCommand,
        FrameType::ClientData, FrameType::Event, FrameType::WeaponAnimation, FrameType::Sound,
        FrameType::ClientDllMessage, FrameType::Normal, FrameType::Stop,
    };

    Frame frame;
    std::size_t count = 0;
    while (reader.Next(frame, error)) {
        CHECK(count < sizeof(expected) / sizeof(expected[0]));
        if (count < sizeof(expected) / sizeof(expected[0])) {
            CHECK(frame.type == expected[count]);
        }

        if (count == 3) {
            CHECK(frame.messageSize == 3);
            CHECK(frame.message != nullptr && frame.message[0] == 1);
            CHECK(frame.netchan.incomingSequence == 2);
            CHECK(frame.info.cmd.msec == 10);
            CHECK(frame.segment == 1);
        }

        if (count == 10) {
            CHECK(frame.messageSize == 0);
        }

        count++;
    }

    CHECK(error.empty());
    CHECK(count == sizeof(expected) / sizeof(expected[0]));
}

void TestRejectedDemos() {
    DemoReader reader;
    std::string error;
    CHECK(!reader.OpenMemory({ 1, 2, 3 }, error));
    CHECK(!error.empty());

    std::vector<std::uint8_t> wrongStamp = BuildDemo();
    wrongStamp[0] = 'X';
    CHECK(!reader.OpenMemory(wrongStamp, error));

    std::vector<std::uint8_t> truncated = BuildDemo();
    truncated.resize(truncated.size() - 1);
    CHECK(!reader.OpenMemory(truncated, error));

    // A frame type the format does not define stops the walk with an error.
    std::vector<std::uint8_t> unknownFrame = BuildDemo();
    unknownFrame[sizeof(cse::demo::LegacyDemoHeader)] = 42;
    CHECK(reader.OpenMemory(unknownFrame, error));
    Frame frame;
    CHECK(!reader.Next(frame, error));
    CHECK(!error.empty());
}

void TestSnapshotRoundTrip(const std::string &directory) {
    const std::string path = directory + "/round-trip.bbsnap";

    SnapshotFileHeader header;
    header.mapName = "de_test";
    header.gameDirectory = "cstrike";
    header.netProtocol = NetProtocol;
    header.recorderEntity = 2;
    header.maxClients = 32;
    constexpr std::uint32_t RecordedMapCrc = 0x9E2BA447u;
    header.mapCrc = RecordedMapCrc;

    bb_player_state players[2] {};
    players[0].entity_index = 1;
    players[0].team = BB_TEAM_CT;
    players[0].origin = { 1.0f, 2.0f, 3.0f };
    players[0].health = -1.0f;
    players[0].weapon_clip = -1;
    players[1].entity_index = 2;
    players[1].team = BB_TEAM_TERRORIST;
    players[1].flags = BB_PLAYER_ALIVE | BB_PLAYER_DUCKING;
    players[1].view_angles = { -10.0f, 90.0f, 0.0f };
    players[1].health = 87.0f;
    players[1].weapon_id = 28;
    players[1].weapon_clip = 30;

    bb_snapshot snapshot {};
    snapshot.time = 3.5f;
    snapshot.players = players;
    snapshot.player_count = 2;
    snapshot.self = 1;
    snapshot.round.flags = BB_ROUND_BOMB_PLANTED;
    snapshot.round.time_remaining = 40.0f;

    constexpr std::uint32_t HostFrame = 1234;
    constexpr std::int32_t ResponseOffset = 2;
    constexpr float PreviousTime = 12.5f;
    constexpr float ResponseTime = 12.52f;
    SnapshotCommands commands;
    commands.hostFrame = HostFrame;
    commands.previous.known = true;
    commands.previous.frameOffset = -1;
    commands.previous.command.view_angles = { -10.0f, 90.0f, 0.0f };
    commands.response.known = true;
    commands.response.frameOffset = ResponseOffset;
    commands.response.command.forward_move = 400.0f;
    commands.response.command.buttons = 0x0201;
    commands.response.command.impulse = 100;
    commands.response.command.msec = 10;
    commands.previous.demoTime = PreviousTime;
    commands.response.demoTime = ResponseTime;

    std::string error;
    {
        SnapshotWriter writer;
        CHECK(writer.Open(path, header, error));
        CHECK(writer.Write(snapshot, commands, error));
        snapshot.self = SnapshotNoSelf;
        snapshot.player_count = 0;
        CHECK(writer.Write(snapshot, SnapshotCommands {}, error));
        CHECK(writer.FramesWritten() == 2);
        CHECK(writer.Close(error));
    }

    SnapshotReader reader;
    CHECK(reader.Open(path, error));
    CHECK(reader.Header().mapName == "de_test");
    CHECK(reader.Header().recorderEntity == 2);
    CHECK(reader.Header().maxClients == 32);
    CHECK(reader.Header().mapCrc == RecordedMapCrc);

    SnapshotFrame frame;
    CHECK(reader.Next(frame, error));
    CHECK(frame.snapshot.player_count == 2);
    CHECK(frame.snapshot.self == 1);
    CHECK(frame.snapshot.round.flags == BB_ROUND_BOMB_PLANTED);
    CHECK(frame.commands.hostFrame == HostFrame);
    CHECK(frame.commands.previous.known);
    CHECK(frame.commands.previous.frameOffset == -1);
    CHECK(frame.commands.previous.command.view_angles.y == 90.0f);
    CHECK(frame.commands.response.known);
    CHECK(frame.commands.response.frameOffset == ResponseOffset);
    CHECK(frame.commands.response.command.forward_move == 400.0f);
    CHECK(frame.commands.response.command.buttons == 0x0201);
    CHECK(frame.commands.response.command.impulse == 100);
    CHECK(frame.commands.response.command.msec == 10);
    CHECK(frame.commands.previous.demoTime == PreviousTime);
    CHECK(frame.commands.response.demoTime == ResponseTime);
    CHECK(frame.players[0].origin.z == 3.0f);
    CHECK(frame.players[0].health == -1.0f);
    CHECK(frame.players[1].flags == (BB_PLAYER_ALIVE | BB_PLAYER_DUCKING));
    CHECK(frame.players[1].view_angles.y == 90.0f);
    CHECK(frame.players[1].weapon_id == 28);
    CHECK(frame.players[1].weapon_clip == 30);

    CHECK(reader.Next(frame, error));
    CHECK(frame.snapshot.player_count == 0);
    CHECK(frame.snapshot.self == SnapshotNoSelf);
    CHECK(!frame.commands.previous.known);
    CHECK(!frame.commands.response.known);
    CHECK(!reader.Next(frame, error));
    CHECK(error.empty());
    std::remove(path.c_str());
}

} // namespace

int main(int argc, char **argv) {
    if (argc != 2) {
        std::fprintf(stderr, "usage: demo_container_tests <scratch directory>\n");
        return 2;
    }

    TestDemoFrames();
    TestRejectedDemos();
    TestSnapshotRoundTrip(argv[1]);

    if (g_failures != 0) {
        std::fprintf(stderr, "%d demo container check(s) failed\n", g_failures);
        return 1;
    }

    std::puts("demo container: all checks passed");
    return 0;
}

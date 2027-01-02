// Runs the demo player of the game client against the proxy core in its own image.
#include "harness.h"

#include "DemoPlayer.h"
#include "HLTV/common/Bitbuffer.h"
#include "HLTV/common/DirectorCmd.h"
#include "HLTV/common/IServer.h"
#include "HLTV/common/IWorld.h"
#include "HLTV/common/types.h"
#include "common/IEngineWrapper.h"
#include "common/event_args.h"
#include "public/native_system_module_abi.h"

#include <algorithm>
#include <cstdio>
#include <iostream>

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

// The player's own copies; its sources declare them the same way.
extern char com_token[];
char* COM_Parse(char* data);
void COM_FileBase(char* in, char* out);
void COM_DefaultExtension(char* path, char* extension);

namespace {
constexpr int StreamBytes = 65536;
const char* g_corePath;

class Hash {
public:
    void Add(const void* data, std::size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (std::size_t i = 0; i < size; ++i) {
            m_Value = (m_Value ^ bytes[i]) * 1099511628211ull;
        }
        ++m_Items;
    }
    unsigned long long Value() const { return m_Value; }
    int Items() const { return m_Items; }

private:
    unsigned long long m_Value = 1469598103934665603ull;
    int m_Items = 0;
};

class TestEngine : public IEngineWrapper, public BaseSystemModule {
public:
    std::vector<std::string> commands;
    std::vector<std::string> sounds;
    int clientBufferBytes = -1;
    int clientDataUpdates = 0;
    int events = 0;
    int animations = 0;
    Hash hash;

    void* QueryInterface(const char* name) override {
        if (cse::modules::Is(name, cse::modules::EngineName)) {
            return static_cast<IEngineWrapper*>(this);
        }
        return BaseSystemModule::QueryInterface(name);
    }
    bool GetViewOrigin(float*) override { return true; }
    bool GetViewAngles(float*) override { return true; }
    int GetTraceEntity() override { return 0; }
    float GetCvarFloat(char*) override { return 0.0f; }
    char* GetCvarString(char*) override { return const_cast<char*>(""); }
    void SetCvar(char*, char*) override {}
    void Cbuf_AddText(char*) override {}
    void DemoUpdateClientData(client_data_s* data) override {
        ++clientDataUpdates;
        hash.Add(data, sizeof(*data));
    }
    void CL_QueueEvent(int, int index, float, event_args_s* arguments) override {
        ++events;
        hash.Add(&index, sizeof(index));
        hash.Add(arguments, sizeof(*arguments));
    }
    void HudWeaponAnim(int sequence, int) override {
        ++animations;
        hash.Add(&sequence, sizeof(sequence));
    }
    void CL_DemoPlaySound(int, char* sample, float, float, int, int) override {
        sounds.push_back(sample);
        hash.Add(sample, std::strlen(sample));
    }
    void ClientDLL_ReadDemoBuffer(int size, unsigned char* buffer) override {
        clientBufferBytes = size;
        hash.Add(buffer, static_cast<std::size_t>(size));
    }
    bool ValidStuffText(const char*) override { return true; }
    void Cbuf_AddFilteredText(char* text) override { commands.push_back(text); }
};

const cse::modules::Factory* CoreFactory() {
    static const cse::modules::Factory* factory = [] {
#ifdef _WIN32
        HMODULE image = LoadLibraryA(g_corePath);
        void* entry = image != nullptr ? reinterpret_cast<void*>(GetProcAddress(image, "CreateInterface")) : nullptr;
#else
        void* image = dlopen(g_corePath, RTLD_NOW | RTLD_LOCAL);
        void* entry = image != nullptr ? dlsym(image, "CreateInterface") : nullptr;
#endif
        Require(entry != nullptr, "The core image did not load");
        return cse::modules::Admit(reinterpret_cast<CreateInterfaceFn>(entry));
    }();
    Require(factory != nullptr, "The core image has no module factory");
    return factory;
}

class Player {
public:
    TestSystem system;
    TestEngine engine;
    DemoPlayer player;
    ISystemModule* server;
    ISystemModule* world;

    Player() {
        engine.Init(&system, 1, const_cast<char*>("engine"));
        server = CoreFactory()->Create(cse::modules::ServerName);
        world = CoreFactory()->Create(cse::modules::WorldName);
        Require(server->Init(&system, 2, const_cast<char*>("DemoServer")), "Server did not start");
        Require(world->Init(&system, 3, const_cast<char*>("DemoWorld")), "World did not start");
        system.modules = {{cse::modules::EngineName, &engine}, {cse::modules::ServerName, server},
            {cse::modules::WorldName, world}};
        Require(player.Init(&system, 4, const_cast<char*>("player")), "The player did not start: " + system.printed);
    }
    ~Player() {
        player.ShutDown();
        CoreFactory()->Release(server);
        CoreFactory()->Release(world);
    }

    // Loads the whole demo, then shows it at 20 frames a second for at most the given number of frames.
    Hash Play(const char* name, int maximumFrames) {
        constexpr double FrameTime = 0.05;
        constexpr int LoadFrames = 4000000;
        Hash hash;
        if (!player.LoadGame(const_cast<char*>(name))) {
            return hash;
        }
        for (int i = 0; i < LoadFrames && cse::modules::Query<IServer>(server, cse::modules::ServerName)->IsConnected();
             ++i) {
            system.time += 0.001;
            server->RunFrame(system.time);
        }
        std::vector<unsigned char> buffer(StreamBytes);
        for (int i = 0; i < maximumFrames; ++i) {
            system.time += FrameTime;
            world->RunFrame(system.time);
            player.RunFrame(system.time);
            const int size = player.ReadDemoMessage(buffer.data(), StreamBytes);
            hash.Add(&size, sizeof(size));
            if (size > 0) {
                hash.Add(buffer.data(), static_cast<std::size_t>(size));
                written.insert(written.end(), buffer.begin(), buffer.begin() + size);
            }
            if (i > 10 && player.GetWorldTime() >= player.GetEndTime()) {
                break;
            }
        }
        return hash;
    }

    Hash PlayBytes(const Bytes& demo) {
        system.fileSystem.files["test.dem"] = demo;
        return Play("test.dem", 200);
    }

    Bytes written;
};

struct Block {
    int command;
    Bytes data;
};

// Blocks of the client are stored with the frame that follows them.
Bytes SessionDemo(const std::vector<Block>& blocks, const Bytes& extra = {}, const SessionOptions& options = {}) {
    DemoFileBuilder demo;
    demo.Packet(1.0f, Signon(options));
    demo.Packet(1.1f, FullFrame(1.0f));
    for (const Block& block : blocks) {
        demo.Block(block.command, 1.1f, block.data);
    }
    Bytes frame = DeltaFrame(1.1f, 2);
    frame.insert(frame.end(), extra.begin(), extra.end());
    demo.Packet(1.15f, frame);
    demo.Packet(1.2f, DeltaFrame(1.2f, 3));
    demo.Packet(1.25f, DeltaFrame(1.3f, 4));
    return demo.Finish();
}

void TestSession() {
    Player player;
    player.PlayBytes(SessionDemo({}));
    Require(player.system.fatalErrors == 0, "A good demo stopped the program: " + player.system.printed);
    Require(player.written.size() > 200, "The player wrote nothing: " + player.system.printed);
    Require(player.player.GetEndTime() > player.player.GetStartTime(), "The demo has no length");
}

void TestCommands() {
    constexpr int ConsoleBlock = 3;
    constexpr int AnimationBlock = 7;
    constexpr int SoundBlock = 8;
    constexpr int ClientBlock = 9;
    const auto sound = [](std::size_t length) {
        return Writer().Long(1).Long(static_cast<std::uint32_t>(length)).Fill(length, 's').Fill(16, 0).bytes;
    };
    {
        // A console command without a terminator, names around the buffer size, and the block after each of them.
        Player player;
        player.PlayBytes(SessionDemo({{ConsoleBlock, Bytes(64, 'c')}, {SoundBlock, sound(255)},
            {SoundBlock, sound(256)}, {SoundBlock, sound(700)}, {AnimationBlock, Bytes(8, 1)}}));
        Require(player.engine.commands.size() == 2 && player.engine.commands[0] == std::string(63, 'c'),
            "A console command was not ended");
        Require(player.engine.sounds.size() == 3, "Sounds were lost: " + std::to_string(player.engine.sounds.size()));
        for (const std::string& name : player.engine.sounds) {
            Require(name == std::string(255, 's'), "A sound name changed");
        }
        Require(player.engine.animations == 1, "The block after a long name was lost");
    }
    for (const int length : {0, 100, 3000}) {
        Player player;
        player.PlayBytes(SessionDemo({{ClientBlock,
            Writer().Long(static_cast<std::uint32_t>(length)).Fill(static_cast<std::size_t>(length), 7).bytes}}));
        // The recorder writes no empty blocks.
        Require(length == 0 || player.engine.clientBufferBytes == length, "Client data changed");
    }
}

void TestDirector() {
    Writer extra;
    // An unknown type, an event, a camera path point and a text of the largest size.
    extra.Byte(51).Byte(5).Byte(77).Long(0);
    extra.Byte(51).Byte(9).Byte(DRC_CMD_EVENT).Short(1).Short(2).Long(3);
    extra.Byte(51).Byte(255).Byte(DRC_CMD_STUFFTEXT).Fill(253, 'x').Byte(0);
    Player player;
    player.PlayBytes(SessionDemo({}, extra.bytes));
    Require(player.system.fatalErrors == 0, "A command stopped the program");
    IObjectContainer* commands = player.player.GetCommands();
    Require(commands->CountElements() == 2, "Wrong number of commands: " + std::to_string(commands->CountElements()));
    const Bytes wanted = {51, 9, DRC_CMD_EVENT, 1, 0, 2, 0, 3, 0, 0, 0};
    Require(std::search(player.written.begin(), player.written.end(), wanted.begin(), wanted.end()) !=
            player.written.end(), "The event did not reach the client");

    DirectorCmd unknown;
    unknown.m_Type = 77;
    Require(player.player.AddCommand(&unknown) == 0, "An unknown command was added");
    unknown.m_Type = -1;
    Require(player.player.AddCommand(&unknown) == 0, "A negative command was added");
}

void TestCommandText() {
    constexpr int TextBytes = 1024;
    const std::string text(5000, 't');
    for (const int type : {DRC_CMD_MESSAGE, DRC_CMD_SOUND, DRC_CMD_BANNER, DRC_CMD_STUFFTEXT}) {
        DirectorCmd command;
        float position[3] = {};
        char out[TextBytes];
        int effect;
        int color;
        float value;
        char* source = const_cast<char*>(text.c_str());
        if (type == DRC_CMD_MESSAGE) {
            command.SetMessageData(1, 2, position, 0, 0, 0, 0, source);
            command.GetMessageData(effect, color, position, value, value, value, value, out);
        } else if (type == DRC_CMD_SOUND) {
            command.SetSoundData(source, 0.5f);
            command.GetSoundData(out, value);
        } else if (type == DRC_CMD_BANNER) {
            command.SetBannerData(source);
            command.GetBannerData(out);
        } else {
            command.SetStuffTextData(source);
            command.GetStuffTextData(out);
        }
        Require(std::string(out) == std::string(TextBytes - 1, 't'), "A long text changed");
        Require(std::strlen(command.ToString()) == TextBytes - 1, "A long description was not cut");
    }
    DirectorCmd command;
    command.SetStuffTextData(const_cast<char*>("echo hi"));
    Require(std::string(command.ToString()) == "STUFFTEXT \"echo hi\"", "A description changed");
}

void TestCommandType() {
    DirectorCmd command;
    Require(command.m_Size == 0 && command.m_Index == 0, "A new command has no size");
    for (const int type : {-1, 16, 200, 0x7FFFFFFF}) {
        command.m_Type = type;
        Require(command.GetName() != nullptr && std::string(command.GetName()) == "UNKNOWN", "A type has a wrong name");
        Require(command.ToString() == nullptr, "An unknown type has a description");
    }
    command.SetEventData(1, 2, 3);
    Require(std::string(command.GetName()) == "EVENT", "A name changed");
    DirectorCmd damaged;
    damaged.m_Type = DRC_CMD_EVENT;
    damaged.m_Size = 1000000;
    command.Copy(&damaged);
    Require(command.m_Size == 0, "A copy trusted a wrong size");
}

void TestCommandTruncated() {
    DirectorCmd source;
    float position[3] = {1, 2, 3};
    char text[] = "text";
    for (int type = DRC_CMD_START; type <= DRC_CMD_WAYPOINTS; ++type) {
        switch (type) {
        case DRC_CMD_START: source.SetStartData(); break;
        case DRC_CMD_EVENT: source.SetEventData(1, 2, 3); break;
        case DRC_CMD_MODE: source.SetModeData(1); break;
        case DRC_CMD_CAMERA: source.SetCameraData(position, position, 90, 1); break;
        case DRC_CMD_TIMESCALE: source.SetTimeScaleData(1); break;
        case DRC_CMD_MESSAGE: source.SetMessageData(1, 2, position, 0, 0, 0, 0, text); break;
        case DRC_CMD_SOUND: source.SetSoundData(text, 1); break;
        case DRC_CMD_STATUS: source.SetStatusData(1, 2, 3); break;
        case DRC_CMD_BANNER: source.SetBannerData(text); break;
        case DRC_CMD_STUFFTEXT: source.SetStuffTextData(text); break;
        case DRC_CMD_CHASE: source.SetChaseData(1, 2, 3, 4); break;
        case DRC_CMD_INEYE: source.SetInEyeData(1); break;
        case DRC_CMD_MAP: source.SetMapData(1, 2, 3); break;
        case DRC_CMD_CAMPATH: source.SetCamPathData(position, position, 90, 1); break;
        default: source.SetWayPoints(0); break;
        }
        BitBuffer wire(512);
        source.WriteToStream(&wire);
        const int size = wire.CurrentSize();
        Require(size == source.m_Size + 3 && wire.data[1] == source.m_Size + 1, "A command has a wrong length");
        // The message number and the length come before the command.
        for (int length = 0; length <= size - 2; ++length) {
            Bytes data(wire.data + 2, wire.data + 2 + length);
            data.reserve(1);
            BitBuffer reader(data.data(), static_cast<unsigned int>(length));
            DirectorCmd command;
            const bool read = command.ReadFromStream(&reader);
            Require(!read || !reader.sizeError, "A cut command was accepted");
            Require(length < size - 2 || read, "A whole command was refused: " + std::to_string(type));
            if (read) {
                Require(command.ToString() != nullptr, "A command has no description");
            }
        }
    }
}

void TestFileNames() {
    const std::pair<const char*, const char*> cases[] = {{"maps/de_dust.bsp", "de_dust"}, {"de_dust", "de_dust"},
        {"a\\b.c", "b"}, {"", ""}, {".", ""}, {"dir/", ""}, {"a", "a"}};
    for (const auto& entry : cases) {
        char out[64] = "unchanged";
        COM_FileBase(const_cast<char*>(entry.first), out);
        Require(std::string(out) == entry.second, std::string("The base of ") + entry.first + " is " + out);
    }
    char path[32] = "";
    COM_DefaultExtension(path, const_cast<char*>(".dem"));
    Require(std::string(path) == ".dem", "An empty path got a wrong extension");
    const std::string text = std::string(3000, 'q') + " next";
    char* rest = COM_Parse(const_cast<char*>(text.c_str()));
    Require(std::strlen(com_token) == 1023 && std::string(rest) == " next", "A long token was not cut");
    const std::string open = "\"" + std::string(3000, 'q');
    rest = COM_Parse(const_cast<char*>(open.c_str()));
    Require(std::strlen(com_token) == 1023 && *rest == 0, "An open string was read past its end");
}

// Where each copy of a text starts.
std::vector<std::size_t> Find(const Bytes& data, const std::string& text) {
    std::vector<std::size_t> found;
    auto at = data.begin();
    while ((at = std::search(at, data.end(), text.begin(), text.end())) != data.end()) {
        found.push_back(static_cast<std::size_t>(at - data.begin()));
        ++at;
    }
    return found;
}

// The client decides which features it uses at the first of the two commands.
void RequirePolicyFirst(const Bytes& data, const std::string& policy, const std::string& what) {
    const std::vector<std::size_t> policies = Find(data, policy);
    const std::vector<std::size_t> serverinfos = Find(data, "fullserverinfo ");
    Require(serverinfos.size() == 1, what + ": serverinfo was sent " + std::to_string(serverinfos.size()) + " times");
    Require(policies.size() == 1, what + ": the policy was sent " + std::to_string(policies.size()) + " times");
    Require(policies[0] < serverinfos[0], what + ": the policy came after serverinfo");
}

void TestFeaturePolicy() {
    const std::string policy = "cse_features \"1,1!211\" \"1 1 200 190 170 500 15 90 15 100\"\n";
    SessionOptions options;
    options.commands = {policy, "fullserverinfo \"\\hostname\\Test\"\n"};
    const Bytes demo = SessionDemo({}, {}, options);
    Player player;
    player.PlayBytes(demo);
    RequirePolicyFirst(player.written, policy, "Playing");

    player.written.clear();
    player.player.SetWorldTime(player.player.GetStartTime(), false);
    std::vector<unsigned char> buffer(StreamBytes);
    Require(player.player.ReadDemoMessage(buffer.data(), StreamBytes) > 0, "Nothing was shown after a jump back");
    Require(Find(buffer, "cse_features").empty(), "A jump back sent the policy again");

    Require(player.player.SaveGame(const_cast<char*>("saved.dem")), "The demo was not saved");
    RequirePolicyFirst(player.system.fileSystem.files["saved.dem"], policy, "Saving");
    player.Play("saved.dem", 200);
    RequirePolicyFirst(player.written, policy, "Playing what was saved");

    player.written.clear();
    player.PlayBytes(demo);
    RequirePolicyFirst(player.written, policy, "Playing again");

    player.written.clear();
    options.commands.erase(options.commands.begin());
    player.PlayBytes(SessionDemo({}, {}, options));
    Require(Find(player.written, "fullserverinfo ").size() == 1, "Serverinfo was lost");
    Require(Find(player.written, "cse_features").empty(), "A demo got the policy of the one before");
}

const Scenario playerScenarios[] = {
    {"command-text", TestCommandText},
    {"command-type", TestCommandType},
    {"command-truncated", TestCommandTruncated},
    {"file-names", TestFileNames},
    {"player-session", TestSession},
    {"player-commands", TestCommands},
    {"player-director", TestDirector},
    {"player-feature-policy", TestFeaturePolicy},
    {nullptr, nullptr},
};
} // namespace

int main(int argc, char** argv) {
    // Compares two builds on real demos: hltv_player_tests replay <core image> <demo>...
    if (argc > 3 && std::strcmp(argv[1], "replay") == 0) {
        constexpr int MaximumFrames = 100000;
        g_corePath = argv[2];
        for (int i = 3; i < argc; ++i) {
            Player player;
            player.system.fileSystem.allowDisk = true;
            const Hash hash = player.Play(argv[i], MaximumFrames);
            std::size_t warnings = 0;
            for (std::size_t at = 0; (at = player.system.printed.find("WARNING", at)) != std::string::npos; ++at) {
                ++warnings;
            }
            std::printf("%s bytes=%zu messages=%d hash=%016llx engine=%d:%016llx commands=%d warnings=%zu fatal=%d\n",
                argv[i], player.written.size(), hash.Items(), hash.Value(), player.engine.hash.Items(),
                player.engine.hash.Value(), player.player.GetCommands()->CountElements(), warnings,
                player.system.fatalErrors);
            std::fflush(stdout);
        }
        return 0;
    }
    if (argc != 3) {
        std::cerr << "Usage: hltv_player_tests <scenario> <core image>\n";
        return 1;
    }
    g_corePath = argv[2];
    const Scenario* const tables[] = {playerScenarios, commonScenarios, nullptr};
    return RunScenarios(tables, argv[1]);
}

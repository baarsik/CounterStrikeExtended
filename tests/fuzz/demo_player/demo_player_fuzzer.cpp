// Gives the demo player of the game client any bytes as a demo file and plays it: first frame by frame, then after
// jumps back and forth, and once more from the file that the player saves.
#include "../hltv_streams/fuzz_system.h"

#include "DemoPlayer.h"
#include "HLTV/common/Bitbuffer.h"
#include "HLTV/common/DirectorCmd.h"
#include "HLTV/common/IServer.h"
#include "HLTV/common/IWorld.h"
#include "HLTV/common/types.h"
#include "common/IEngineWrapper.h"
#include "common/event_args.h"
#include "common/ref_params.h"
#include "public/native_system_module_abi.h"

#include <memory>

// See core_exports.cpp.
extern "C" void* CreateCoreInterface(const char* name, int* result);
extern "C" void AlignCoreCaches(ISystemModule* world);

namespace {
constexpr int StreamBytes = 65536;
constexpr int MaximumLoadFrames = 200; // The server module reads up to 33 packets in each.
constexpr double FrameTime = 0.05;
constexpr const char* PlayedDemo = "test.dem";

// The first byte of an input.
constexpr int ForceHltvOption = 1;
constexpr int EditOption = 2;

enum PlayerCommand { JumpCommand = 1, ForceHltvCommand = 2, PauseCommand = 3, SpeedCommand = 4, SaveCommand = 6 };

volatile unsigned readBytes = 0;

void ReadAll(const void* data, std::size_t size) {
    const auto* bytes = static_cast<const unsigned char*>(data);
    unsigned sum = 0;
    for (std::size_t i = 0; i < size; ++i) {
        sum += bytes[i];
    }
    readBytes = readBytes + sum;
}

class FuzzEngine : public IEngineWrapper, public BaseSystemModule {
public:
    void* QueryInterface(const char* name) override {
        if (cse::modules::Is(name, cse::modules::EngineName)) {
            return static_cast<IEngineWrapper*>(this);
        }
        return BaseSystemModule::QueryInterface(name);
    }
    bool GetViewOrigin(float* origin) override {
        std::memset(origin, 0, 3 * sizeof(float));
        return true;
    }
    bool GetViewAngles(float* angles) override {
        std::memset(angles, 0, 3 * sizeof(float));
        return true;
    }
    int GetTraceEntity() override { return 0; }
    float GetCvarFloat(char*) override { return 0.0f; }
    char* GetCvarString(char*) override { return const_cast<char*>(""); }
    void SetCvar(char* name, char* value) override {
        ReadAll(name, std::strlen(name));
        ReadAll(value, std::strlen(value));
    }
    void Cbuf_AddText(char* text) override { ReadAll(text, std::strlen(text)); }
    void DemoUpdateClientData(client_data_s* data) override { ReadAll(data, sizeof(*data)); }
    void CL_QueueEvent(int, int, float, event_args_s* arguments) override { ReadAll(arguments, sizeof(*arguments)); }
    void HudWeaponAnim(int, int) override {}
    void CL_DemoPlaySound(int, char* sample, float, float, int, int) override { ReadAll(sample, std::strlen(sample)); }
    void ClientDLL_ReadDemoBuffer(int size, unsigned char* buffer) override {
        ReadAll(buffer, static_cast<std::size_t>(size));
    }
    bool ValidStuffText(const char* text) override { return text[0] != '!'; }
    void Cbuf_AddFilteredText(char* text) override { ReadAll(text, std::strlen(text)); }
};

class Session {
public:
    Session() {
        const cse::modules::Factory* core = CoreFactory();
        engine.Init(&system, 1, const_cast<char*>("engine"));
        serverModule = core->Create(cse::modules::ServerName);
        worldModule = core->Create(cse::modules::WorldName);
        Require(serverModule->Init(&system, 2, const_cast<char*>("DemoServer")), "Server did not start");
        Require(worldModule->Init(&system, 3, const_cast<char*>("DemoWorld")), "World did not start");
        server = cse::modules::Query<IServer>(serverModule, cse::modules::ServerName);
        system.modules = {{cse::modules::EngineName, &engine}, {cse::modules::ServerName, serverModule},
            {cse::modules::WorldName, worldModule}};
        Require(player.Init(&system, 4, const_cast<char*>("player")), "The player did not start");
    }
    ~Session() {
        AlignCoreCaches(worldModule);
        player.ShutDown();
        CoreFactory()->Release(serverModule);
        CoreFactory()->Release(worldModule);
    }

    bool Load(const char* name) {
        if (!player.LoadGame(const_cast<char*>(name))) {
            return false;
        }
        for (int i = 0; i < MaximumLoadFrames && server->IsConnected(); ++i) {
            system.time += FrameTime;
            server->RunFrame(system.time);
        }
        return true;
    }

    // What the client does in each of its frames.
    void Show(int frames) {
        for (int i = 0; i < frames; ++i) {
            system.time += FrameTime;
            worldModule->RunFrame(system.time);
            player.RunFrame(system.time);
            const int size = player.ReadDemoMessage(buffer.data(), StreamBytes);
            if (size > 0) {
                Require(size <= StreamBytes, "The message is longer than the buffer");
                ReadAll(buffer.data(), static_cast<std::size_t>(size));
            }
            int state[7] = {};
            player.ReadNetchanState(&state[0], &state[1], &state[2], &state[3], &state[4], &state[5], &state[6]);
            ref_params_t view{};
            float angles[3] = {};
            int model = 0;
            player.GetDemoViewInfo(&view, angles, &model);
            player.GetStatusLine();
        }
    }

    void Command(int number, const std::string& line) {
        player.ExecuteCommand(number, const_cast<char*>(line.c_str()));
    }

    void ReadCommands() {
        IObjectContainer* commands = player.GetCommands();
        for (void* entry = commands->GetFirst(); entry != nullptr; entry = commands->GetNext()) {
            const char* text = static_cast<DirectorCmd*>(entry)->ToString();
            if (text != nullptr) {
                ReadAll(text, std::strlen(text));
            }
        }
    }

    FuzzSystem system;
    FuzzEngine engine;
    DemoPlayer player;

private:
    static const cse::modules::Factory* CoreFactory() {
        static const cse::modules::Factory* factory =
            cse::modules::Admit(reinterpret_cast<CreateInterfaceFn>(CreateCoreInterface));
        Require(factory != nullptr, "The core has no module factory");
        return factory;
    }

    ISystemModule* serverModule = nullptr;
    ISystemModule* worldModule = nullptr;
    IServer* server = nullptr;
    Bytes buffer = Bytes(StreamBytes);
};
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    constexpr int FirstFrames = 40;
    constexpr int JumpFrames = 6;
    if (size == 0) {
        return 0;
    }
    const int options = data[0];
    const auto session = std::make_unique<Session>();
    session->system.fileSystem.files[PlayedDemo] = Bytes(data + 1, data + size);
    session->Command(ForceHltvCommand, (options & ForceHltvOption) != 0 ? "dem_forcehltv 1" : "dem_forcehltv 0");
    if (!session->Load(PlayedDemo)) {
        return 0;
    }
    session->player.SetEditMode((options & EditOption) != 0);
    session->Show(FirstFrames);
    session->ReadCommands();
    for (const char* jump : {"dem_jump -100000", "dem_jump 0.3", "dem_jump -0.2", "dem_jump 100000", "dem_jump -0.5"}) {
        session->Command(JumpCommand, jump);
        session->Show(1);
        session->Command(PauseCommand, "dem_pause 0");
        session->Show(JumpFrames);
    }
    session->Command(SpeedCommand, "dem_speed 4");
    session->Show(JumpFrames);
    session->Command(SaveCommand, "dem_save saved.dem");
    if (session->Load("saved.dem")) {
        session->Show(JumpFrames);
    }
    session->player.Stop();
    session->Show(1);
    return 0;
}

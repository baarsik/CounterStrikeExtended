// Built against the ReHLDS headers instead of the Half-Life SDK of the other files; the two cannot be mixed.
#include "rehlds.h"

#include "osconfig.h"
#include "archtypes.h"

// rehlds_api.h expects these from headers that this module does not need.
typedef float vec_t;
typedef vec_t vec3_t[3];
struct DLL_FUNCTIONS;
typedef struct cvar_s cvar_t;
enum sv_delta_s : int;

#include "rehlds_api.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <algorithm>
#include <cctype>
#include <string_view>

namespace {

constexpr int kStuffText = 9; // svc_stufftext of protocol 48

bool EqualIgnoringCase(std::string_view left, std::string_view right) {
    return std::equal(left.begin(), left.end(), right.begin(), right.end(), [](unsigned char a, unsigned char b) {
        return std::tolower(a) == std::tolower(b);
    });
}

IRehldsApi* api = nullptr;
JoinCommand joinCommand = nullptr;
ServerinfoSent serverinfoSent = nullptr;
int runningCommands = 0; // Console commands that OnServerCommand is waiting for.

using CreateInterfaceFunction = void* (*)(const char* name, int* result);

CreateInterfaceFunction EngineFactory() {
#ifdef _WIN32
    const HMODULE engine = GetModuleHandleA("swds.dll");
    return engine ? reinterpret_cast<CreateInterfaceFunction>(GetProcAddress(engine, "CreateInterface")) : nullptr;
#else
    // The engine is loaded already and stays loaded.
    void* engine = dlopen("engine_i486.so", RTLD_NOW | RTLD_NOLOAD);
    if (!engine) {
        return nullptr;
    }
    const auto factory = reinterpret_cast<CreateInterfaceFunction>(dlsym(engine, "CreateInterface"));
    dlclose(engine);
    return factory;
#endif
}

void OnSendServerinfo(IRehldsHook_SV_SendServerinfo* chain, sizebuf_t* message, IGameClient* client) {
    chain->callNext(message, client);

    const std::string command = joinCommand(client->GetId() + 1);
    const int bytes = static_cast<int>(sizeof(byte) + command.size() + 1);
    if (command.empty() || bytes > message->maxsize - message->cursize) {
        return;
    }
    const RehldsFuncs_t* functions = api->GetFuncs();
    functions->MSG_WriteByte(message, kStuffText);
    functions->MSG_WriteString(message, command.c_str());
}

// ReHLDS calls this with the first word of a console command.
void OnServerCommand(IRehldsHook_ExecuteServerStringCmd* chain, const char* name, cmd_source_t source,
                     IGameClient* client) {
    const bool isServerinfo = source == src_command && EqualIgnoringCase(name, "serverinfo");
    ++runningCommands;
    chain->callNext(name, source, client);
    --runningCommands;
    if (isServerinfo && serverinfoSent) {
        serverinfoSent();
    }
}

// The console command "meta unload" can unload this module while OnServerCommand waits for that command. Windows would
// remove the code it returns to, so the module then stays in memory. Linux keeps it by itself.
void StayLoadedForRunningCommand() {
#ifdef _WIN32
    if (runningCommands > 0) {
        HMODULE module = nullptr;
        GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_PIN | GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS,
                           reinterpret_cast<const char*>(&StayLoadedForRunningCommand), &module);
    }
#endif
}

} // namespace

RehldsResult RehldsConnect() {
    const CreateInterfaceFunction factory = EngineFactory();
    auto* found = factory ? static_cast<IRehldsApi*>(factory(VREHLDS_HLDS_API_VERSION, nullptr)) : nullptr;
    if (!found) {
        return RehldsResult::Missing;
    }
    // A minor version only adds to the interface, so every one is enough.
    if (found->GetMajorVersion() != REHLDS_API_VERSION_MAJOR) {
        return RehldsResult::WrongVersion;
    }
    api = found;
    return RehldsResult::Ok;
}

void RehldsHook(JoinCommand command, ServerinfoSent sent) {
    if (!api || joinCommand) {
        return;
    }
    joinCommand = command;
    serverinfoSent = sent;
    api->GetHookchains()->SV_SendServerinfo()->registerHook(OnSendServerinfo);
    api->GetHookchains()->ExecuteServerStringCmd()->registerHook(OnServerCommand);
}

void RehldsUnhook() {
    if (!joinCommand) {
        return;
    }
    api->GetHookchains()->SV_SendServerinfo()->unregisterHook(OnSendServerinfo);
    api->GetHookchains()->ExecuteServerStringCmd()->unregisterHook(OnServerCommand);
    joinCommand = nullptr;
    serverinfoSent = nullptr;
    StayLoadedForRunningCommand();
}

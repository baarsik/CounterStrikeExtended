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

namespace {

constexpr int kStuffText = 9; // svc_stufftext of protocol 48

IRehldsApi* api = nullptr;
JoinCommand joinCommand = nullptr;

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

void RehldsSendOnJoin(JoinCommand command) {
    if (!api || joinCommand) {
        return;
    }
    joinCommand = command;
    api->GetHookchains()->SV_SendServerinfo()->registerHook(OnSendServerinfo);
}

void RehldsStopSending() {
    if (!joinCommand) {
        return;
    }
    api->GetHookchains()->SV_SendServerinfo()->unregisterHook(OnSendServerinfo);
    joinCommand = nullptr;
}

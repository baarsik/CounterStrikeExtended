// Linux loads the dedicated cohort like the Windows host: the engine and
// filesystem images come from the runtime root, and every consumed interface
// view must belong to the image whose factory returned it. Linux has no
// standalone VGUI admin GUI, so only console sessions open modules here.
#include "DedicatedModuleSet.h"
#include "../../public/native_dedicated_abi.h"
#include "../../public/native_filesystem_module.h"
#include "../../public/runtime_module_names.h"
#include <dlfcn.h>
#include <string>

namespace cse::dedicated {
DedicatedModuleSet::~DedicatedModuleSet() noexcept {
    Close();
}

bool DedicatedModuleSet::Open(const char* root, bool gui, std::string& error) {
    if (!IsClosed() || !root || root[0] != '/') {
        error = "Dedicated modules require a closed owner and an absolute runtime root";
        return false;
    }
    if (gui) {
        error = "The Linux dedicated server has no GUI; start hlds with -console";
        return false;
    }
    shutdown_ = false;
    retired_ = false;
    shutdownResult_ = 0;
    const std::string base(root);
    // The engine finds vgui.so and the other provider libraries through its own $ORIGIN run path.
    const std::string enginePath = base + "/" + runtime_modules::DedicatedEngine;
    engineModule_ = dlopen(enginePath.c_str(), RTLD_NOW | RTLD_LOCAL);
    if (!engineModule_) {
        const char* reason = dlerror();
        error = std::string("Cannot load the dedicated engine: ") + (reason ? reason : enginePath);
        return false;
    }
    const std::string filesystemPath = base + "/" + runtime_modules::FileSystem;
    filesystemModule_ = cse_platform::LoadModule(filesystemPath.c_str(), cse_platform::ModuleFallback::None);
    filesystemFactory_ = filesystem_abi::CheckedFactory(filesystemModule_);
    engineFactory_ = reinterpret_cast<CreateInterfaceFn>(cse_platform::GetSymbol(engineModule_, "CreateInterface"));
    if (!filesystemFactory_ || !engineFactory_) {
        error = "Missing or incompatible engine/filesystem factory";
        Close();
        return false;
    }
    auto* engine = static_cast<IDedicatedServerAPI*>(engineFactory_("VENGINE_HLDS_API_VERSION002", nullptr));
    auto* admin = static_cast<IGameServerData*>(engineFactory_("GameServerData001", nullptr));
    auto* filesystem = static_cast<IFileSystem*>(filesystemFactory_("VFileSystem009", nullptr));
    constexpr std::size_t DedicatedMethods = 5;
    constexpr std::size_t AdminMethods = 2;
    if (!dedicated_abi::ViewCompatible<IDedicatedServerAPI>(engine, engineFactory_, DedicatedMethods) ||
        !dedicated_abi::ViewCompatible<IGameServerData>(admin, engineFactory_, AdminMethods) ||
        !dedicated_abi::ViewCompatible<IFileSystem>(filesystem, filesystemFactory_, filesystem_abi::PrefixMethods)) {
        error = "Provider returned an invalid interface view or foreign physical slots";
        Close();
        return false;
    }
    engine_ = engine;
    admin_ = admin;
    filesystem_ = filesystem;
    return true;
}

bool DedicatedModuleSet::Initialize(char* base, char* command, CreateInterfaceFn host) {
    return engine_ && engine_->Init(base, command, host, filesystemFactory_);
}

bool DedicatedModuleSet::Frame() {
    return engine_ && engine_->RunFrame();
}

void DedicatedModuleSet::AddText(char* text) {
    if (engine_) {
        engine_->AddConsoleText(text);
    }
}

void DedicatedModuleSet::Status(float* fps, int* active, int* maximum, char* map) {
    if (engine_) {
        engine_->UpdateStatus(fps, active, maximum, map);
    }
}

int DedicatedModuleSet::Shutdown() noexcept {
    if (engine_ && !shutdown_) {
        shutdownResult_ = engine_->Shutdown();
        shutdown_ = true;
    }
    return shutdownResult_;
}

bool DedicatedModuleSet::Retire() noexcept {
    Shutdown();
    retired_ = true;
    return true;
}

void DedicatedModuleSet::Close() noexcept {
    Retire();
    engine_ = nullptr;
    admin_ = nullptr;
    engineFactory_ = nullptr;
    retire_ = nullptr;
    filesystem_ = nullptr;
    filesystemFactory_ = nullptr;
    cse_platform::UnloadModule(engineModule_);
    engineModule_ = nullptr;
    cse_platform::UnloadModule(filesystemModule_);
    filesystemModule_ = nullptr;
}
} // namespace cse::dedicated

// Part of the core's image: what the program needs from it.
#include "../hltv_streams/world_caches.h"

#ifdef _WIN32
#define CORE_EXPORT __declspec(dllexport)
#else
#define CORE_EXPORT __attribute__((visibility("default")))
#endif

extern "C" void* CreateInterface(const char* name, int* result);

extern "C" CORE_EXPORT void* CreateCoreInterface(const char* name, int* result) {
    return CreateInterface(name, result);
}

extern "C" CORE_EXPORT void AlignCoreCaches(ISystemModule* world) {
    auto* found = static_cast<IWorld*>(world->QueryInterface(cse::modules::WorldName));
    AlignCaches(*static_cast<World*>(found));
}

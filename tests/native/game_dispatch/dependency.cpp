#include "dependency.h"

namespace {
int dependencyCalls = 0;
}

extern "C" {
// Shaped like an entity factory, so a lookup that searches dependencies would accept it.
CSE_DISPATCH_DEPENDENCY_API void DependencyEntity(entvars_s*) {
    ++dependencyCalls;
}

CSE_DISPATCH_DEPENDENCY_API int DependencyCalls() {
    return dependencyCalls;
}
}

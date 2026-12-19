#pragma once

struct entvars_s;

// A library the dispatch modules link against, standing in for the C runtime and other dependencies a
// game library has. Its exports must never be accepted as the game library's own entity factories.
#if defined(_WIN32)
#if defined(CSE_DISPATCH_DEPENDENCY_BUILD)
#define CSE_DISPATCH_DEPENDENCY_API __declspec(dllexport)
#else
#define CSE_DISPATCH_DEPENDENCY_API __declspec(dllimport)
#endif
#else
#define CSE_DISPATCH_DEPENDENCY_API __attribute__((visibility("default")))
#endif

extern "C" {
CSE_DISPATCH_DEPENDENCY_API void DependencyEntity(entvars_s*);
CSE_DISPATCH_DEPENDENCY_API int DependencyCalls();
}

#pragma once

#if defined( SWDS_DLL )
#define ENGINE_BUILD_TIME "19:00:16"
#else
#define ENGINE_BUILD_TIME "19:06:31"
#endif

constexpr char PROJECT_URL[] = "https://github.com/baarsik/CounterStrikeExtended";

int		build_number();

// The release version, or "devbuild" for a build made outside the release workflow.
const char* build_version();

// The commit this engine was built from, with "-dirty" when it had local changes.
const char* build_commit();

// The day of the build in UTC, as YYYY-MM-DD.
const char* build_date();

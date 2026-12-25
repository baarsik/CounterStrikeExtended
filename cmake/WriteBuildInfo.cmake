# Build step: writes the version, commit and build date that the version command prints.
# CSE_ROOT is the source tree, OUTPUT the header and VERSION the release version.
# The header keeps its time stamp while its contents stay the same, so it does not
# cause needless rebuilds.
cmake_minimum_required(VERSION 3.25)
set(commit "")
# A source archive has no .git; do not report the commit of an enclosing repository.
if(EXISTS "${CSE_ROOT}/.git")
  find_program(GIT_EXECUTABLE git)
  if(GIT_EXECUTABLE)
    execute_process(COMMAND "${GIT_EXECUTABLE}" -C "${CSE_ROOT}" describe --always --exclude=* --abbrev=10 --dirty
      OUTPUT_VARIABLE commit OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
  endif()
endif()
if(commit STREQUAL "")
  set(commit unknown)
endif()
# Honors SOURCE_DATE_EPOCH.
string(TIMESTAMP date "%Y-%m-%d" UTC)
file(CONFIGURE OUTPUT "${OUTPUT}" CONTENT [=[
#pragma once

#define CSE_BUILD_VERSION "@VERSION@"
#define CSE_BUILD_COMMIT "@commit@"
#define CSE_BUILD_DATE "@date@"
]=] @ONLY)

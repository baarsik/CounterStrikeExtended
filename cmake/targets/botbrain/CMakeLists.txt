# Authoritative CMake build definition; edit this file directly.
# Game-independent bot library, linked into cs_server. It has no runtime output
# of its own and must not include engine or GameDLL headers.
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
add_library(botbrain STATIC ${CSE_BOTBRAIN_SOURCES})
target_include_directories(botbrain PUBLIC "${CSE_BOTBRAIN_INCLUDE_DIR}")
if(MSVC)
  target_include_directories(botbrain PRIVATE "${CSE_BOTBRAIN_PRIVATE_INCLUDE_DIR}")
else()
  # Quoted includes only: the library's features.h must not hide glibc's <features.h>.
  target_compile_options(botbrain PRIVATE "-iquote${CSE_BOTBRAIN_PRIVATE_INCLUDE_DIR}")
endif()
target_compile_features(botbrain PRIVATE cxx_std_17)
# It becomes a part of the server module, a shared object.
set_target_properties(botbrain PROPERTIES
  CXX_STANDARD 17 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO
  POSITION_INDEPENDENT_CODE ON
  ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib/$<CONFIG>/botbrain"
  PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols/$<CONFIG>/botbrain"
  COMPILE_PDB_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/symbols/$<CONFIG>/botbrain"
  COMPILE_PDB_NAME "botbrain-compile")
target_compile_definitions(botbrain PRIVATE $<$<CONFIG:Release>:NDEBUG>)
if(MSVC)
  # cs_server links the dynamic CRT; a static library must match it.
  set_property(TARGET botbrain PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_compile_options(botbrain PRIVATE /W4 /EHsc /fp:precise
    "$<$<CONFIG:Debug>:/Od;/Zi>" "$<$<CONFIG:Release>:/O2>")
  # The rollout recorder uses portable stdio, like the runtime targets that define this.
  target_compile_definitions(botbrain PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
  # Callable inside the linking module only; never adds to its exported symbols.
  set_target_properties(botbrain PROPERTIES CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN YES)
  # No fused multiply-add: features and model outputs must match the offline
  # tools' and the trainer's on every platform, as MSVC's /fp:precise does.
  target_compile_options(botbrain PRIVATE -Wall -Wextra -fno-exceptions -ffp-contract=off
    "$<$<CONFIG:Debug>:-O0;-g>" "$<$<CONFIG:Release>:-O3>")
endif()

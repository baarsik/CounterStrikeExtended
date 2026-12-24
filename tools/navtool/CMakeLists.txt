cmake_minimum_required(VERSION 3.25)
# Exports the bots' generated navigation of a map for viewer.html. It is a
# development tool, separate from the runtime build and its outputs.
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseNavTool LANGUAGES CXX)
option(CSE_ENABLE_SANITIZERS "Instrument the navigation tool" OFF)
set(CSE_SDK_DIR "${CSE_ROOT}/src")
include("${CSE_ROOT}/cmake/targets/botbrain/Sources.cmake")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")

add_executable(navtool main.cpp ${CSE_NAVTOOL_SOURCES} ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
target_compile_features(navtool PRIVATE cxx_std_17)
target_include_directories(navtool PRIVATE "${CSE_BOTBRAIN_INCLUDE_DIR}" "${CSE_SDK_DIR}")
target_compile_definitions(navtool PRIVATE "$<$<CONFIG:Release>:NDEBUG>")
if(MSVC)
  target_include_directories(navtool PRIVATE "${CSE_BOTBRAIN_PRIVATE_INCLUDE_DIR}")
  target_compile_definitions(navtool PRIVATE _CRT_SECURE_NO_WARNINGS)
  target_compile_options(navtool PRIVATE /W4 /EHsc /fp:precise "$<$<CONFIG:Release>:/O2>" "$<$<CONFIG:Debug>:/Od;/Zi>")
else()
  # Quoted includes only: the library's features.h must not hide glibc's <features.h>.
  target_compile_options(navtool PRIVATE "-iquote${CSE_BOTBRAIN_PRIVATE_INCLUDE_DIR}")
  # No fused multiply-add: the graph must be the one the server generates.
  target_compile_options(navtool PRIVATE -Wall -Wextra -fno-exceptions -ffp-contract=off
    "$<$<CONFIG:Release>:-O2>" "$<$<CONFIG:Debug>:-O0;-g>")
  if(CSE_ENABLE_SANITIZERS)
    target_compile_options(navtool PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
    target_link_options(navtool PRIVATE -fsanitize=address,undefined)
  endif()
endif()

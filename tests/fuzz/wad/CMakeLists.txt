cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzWad LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(extract "${CSE_ROOT}/tests/native/wad_loading/extract_loader.py")
set(source "${CSE_ROOT}/src/engine/wad.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${source}" "${extract}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${source}" "#define MAX_WADS"
    "${CMAKE_CURRENT_BINARY_DIR}/actual_loader.inc" COMMAND_ERROR_IS_FATAL ANY)
cse_add_fuzzer(wad_fuzzer 200000 wad_fuzzer.cpp)
target_include_directories(wad_fuzzer PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}" "${CSE_ROOT}/src/common" "${CSE_ROOT}/src/engine")

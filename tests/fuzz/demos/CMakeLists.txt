cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzDemos LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set(extract "${CMAKE_CURRENT_LIST_DIR}/extract_helpers.py")
set(helperSources common mathlib tmessage cl_parse cl_parsefn)
list(TRANSFORM helperSources PREPEND "${engine}/")
list(TRANSFORM helperSources APPEND ".cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}"
    "${CSE_ROOT}/tests/native/client_messages/extract.py" ${helperSources})
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${engine}" "${CMAKE_CURRENT_BINARY_DIR}"
    COMMAND_ERROR_IS_FATAL ANY)

cse_add_fuzzer(demos_fuzzer 40000 demos_fuzzer.cpp engine.cpp "${engine}/cl_demo.cpp")
target_include_directories(demos_fuzzer PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(demos_fuzzer SYSTEM PRIVATE "${engine}" "${CSE_ROOT}/src/common" "${CSE_ROOT}/src/public"
    "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/cl_dll" "${CSE_ROOT}/src/utils/vgui/include"
    "${CSE_ROOT}/src/external/SDL3/include")
if(NOT MSVC)
    target_compile_options(demos_fuzzer PRIVATE -Wno-write-strings -Wno-invalid-offsetof
        -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
endif()

cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzNetFragments LANGUAGES C CXX)
find_package(BZip2 REQUIRED)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set(client "${CMAKE_CURRENT_LIST_DIR}/../client_messages")
set(extract "${CMAKE_CURRENT_LIST_DIR}/extract_network.py")
set(suiteExtract "${CSE_ROOT}/tests/native/server_hardening/extract.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}" "${suiteExtract}"
    "${engine}/common.cpp" "${engine}/net_ws.cpp" "${engine}/sv_main.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${engine}" "${CMAKE_CURRENT_BINARY_DIR}"
    COMMAND_ERROR_IS_FATAL ANY)

cse_add_fuzzer(net_fragments_fuzzer 50000 net_fragments_fuzzer.cpp engine.cpp "${client}/tracked_memory.cpp"
    "${engine}/net_chan.cpp")
target_link_libraries(net_fragments_fuzzer PRIVATE BZip2::BZip2)
target_include_directories(net_fragments_fuzzer PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}"
    "${client}")
target_include_directories(net_fragments_fuzzer SYSTEM PRIVATE "${engine}" "${CSE_ROOT}/src/common"
    "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/cl_dll"
    "${CSE_ROOT}/src/utils/vgui/include" "${CSE_ROOT}/src/external/SDL3/include")
if(NOT MSVC)
    target_compile_options(net_fragments_fuzzer PRIVATE -Wno-write-strings -Wno-invalid-offsetof
        -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
endif()

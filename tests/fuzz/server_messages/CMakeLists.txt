cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzServerMessages LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set(client "${CMAKE_CURRENT_LIST_DIR}/../client_messages")
set(extract "${CMAKE_CURRENT_LIST_DIR}/extract_server.py")
set(suiteExtract "${CSE_ROOT}/tests/native/server_hardening/extract.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}" "${suiteExtract}"
    "${engine}/host.cpp" "${engine}/host_cmd.cpp" "${engine}/sv_main.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${engine}" "${CMAKE_CURRENT_BINARY_DIR}"
    COMMAND_ERROR_IS_FATAL ANY)

set(production sv_user sv_upld com_custom cmd common delta info unicode_strtools mathlib)
list(TRANSFORM production PREPEND "${engine}/")
list(TRANSFORM production APPEND ".cpp")
cse_add_fuzzer(server_messages_fuzzer 15000 server_messages_fuzzer.cpp engine.cpp "${client}/logo.cpp"
    "${client}/tracked_memory.cpp" "${CSE_ROOT}/src/public/cse_features.cpp" ${production})
# tracked_memory.cpp has a faster one.
set_source_files_properties("${engine}/common.cpp" PROPERTIES COMPILE_DEFINITIONS Q_memset=EngineMemset)
target_compile_definitions(server_messages_fuzzer PRIVATE CSE_DEDICATED_ENGINE)
target_include_directories(server_messages_fuzzer PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}"
    "${client}")
target_include_directories(server_messages_fuzzer SYSTEM PRIVATE "${engine}" "${CSE_ROOT}/src/common"
    "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/cl_dll"
    "${CSE_ROOT}/src/utils/vgui/include" "${CSE_ROOT}/src/external/SDL3/include")
if(NOT MSVC)
    target_compile_options(server_messages_fuzzer PRIVATE -Wno-write-strings -Wno-invalid-offsetof
        -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
    # A player can send any resource type. The server checks the type after it has stored it.
    target_compile_options(server_messages_fuzzer PRIVATE -fno-sanitize=enum)
endif()

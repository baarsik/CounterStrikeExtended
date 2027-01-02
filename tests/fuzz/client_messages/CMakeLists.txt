cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzClientMessages LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set(extract "${CMAKE_CURRENT_LIST_DIR}/extract_client.py")
set(suiteExtract "${CSE_ROOT}/tests/native/client_messages/extract.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}" "${suiteExtract}"
    "${engine}/cl_main.cpp" "${engine}/cl_pred.cpp" "${engine}/sv_main.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${engine}" "${CMAKE_CURRENT_BINARY_DIR}"
    COMMAND_ERROR_IS_FATAL ANY)

set(production cl_parse cl_parsefn cl_clock cl_ents cl_tent r_part r_efx delta common com_custom cse_client_features
    cse_client_messages info cl_extrap tmessage unicode_strtools mathlib)
list(TRANSFORM production PREPEND "${engine}/")
list(TRANSFORM production APPEND ".cpp")
cse_add_fuzzer(client_messages_fuzzer 25000 client_messages_fuzzer.cpp engine.cpp logo.cpp
    tracked_memory.cpp ${production} "${CSE_ROOT}/tests/native/cse_features/test_feature_table.cpp"
    "${CSE_ROOT}/src/public/cse_features.cpp" "${CSE_ROOT}/src/public/cse_fog.cpp"
    "${CSE_ROOT}/src/public/cse_messages.cpp" "${CSE_ROOT}/src/public/interface.cpp")
# tracked_memory.cpp has a faster one.
set_source_files_properties("${engine}/common.cpp" PROPERTIES COMPILE_DEFINITIONS Q_memset=EngineMemset)
target_include_directories(client_messages_fuzzer PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(client_messages_fuzzer SYSTEM PRIVATE "${engine}" "${CSE_ROOT}/src/common"
    "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/cl_dll"
    "${CSE_ROOT}/src/utils/vgui/include" "${CSE_ROOT}/src/external/SDL3/include")
if(NOT MSVC)
    target_compile_options(client_messages_fuzzer PRIVATE -Wno-write-strings -Wno-invalid-offsetof
        -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
    # A server can send any type and any time. A resource of an unknown type is passed over, and a time that does not
    # fit into an integer only gives a wrong time. The address checks still see an index that was made this way.
    target_compile_options(client_messages_fuzzer PRIVATE -fno-sanitize=enum,float-cast-overflow)
    # The sum of all file sizes from the server is only shown.
    set_source_files_properties("${engine}/com_custom.cpp" PROPERTIES
        COMPILE_OPTIONS -fno-sanitize=signed-integer-overflow)
endif()

cmake_minimum_required(VERSION 3.25)
project(CseClientMessages LANGUAGES CXX)
include(CheckCXXCompilerFlag)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_CLIENT_ENGINE "${CSE_ROOT}/src/engine" CACHE PATH "Current or reference engine source directory")
option(CSE_CLIENT_SANITIZERS "Instrument the client functions with ASan and UBSan" OFF)

set(sources cdll_int.cpp cl_demo.cpp cl_ents.cpp cl_main.cpp cl_parse.cpp cl_parsefn.cpp cl_pred.cpp cl_tent.cpp
    cmd.cpp common.cpp delta.cpp download.cpp sv_main.cpp tmessage.cpp)
list(TRANSFORM sources PREPEND "${CSE_CLIENT_ENGINE}/")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${sources} extract.py)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${CSE_CLIENT_ENGINE}" "${CMAKE_CURRENT_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)

# The Counter-Strike delta table that cs_server stages: ReGameDLL's, with the part of the CSE patch that changes it.
set(regamedll "${CSE_ROOT}/src/external/regamedll")
set(patch "${CSE_ROOT}/src/cstrike/regamedll/cse.patch")
set(staged "${CMAKE_CURRENT_BINARY_DIR}/regamedll")
if(NOT EXISTS "${regamedll}/dist/delta.lst")
    message(FATAL_ERROR "Initialize the ReGameDLL submodule with git submodule update --init src/external/regamedll")
endif()
find_package(Git REQUIRED)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${regamedll}/dist/delta.lst" "${patch}")
file(REMOVE_RECURSE "${staged}")
file(COPY "${regamedll}/dist/delta.lst" DESTINATION "${staged}/dist")
execute_process(COMMAND "${CMAKE_COMMAND}" -E env "GIT_CEILING_DIRECTORIES=${CMAKE_CURRENT_BINARY_DIR}"
    "${GIT_EXECUTABLE}" apply --include=dist/delta.lst --ignore-space-change --whitespace=nowarn "${patch}"
    WORKING_DIRECTORY "${staged}" COMMAND_ERROR_IS_FATAL ANY)

set(shared_sources engine.cpp "${CSE_CLIENT_ENGINE}/delta.cpp"
    "${CSE_CLIENT_ENGINE}/http_download_policy.cpp" "${CSE_CLIENT_ENGINE}/unicode_strtools.cpp"
    "${CSE_ROOT}/src/public/cse_features.cpp" "${CSE_ROOT}/src/public/cse_fog.cpp")
add_executable(client_messages_tests message_tests.cpp client_stand_ins.cpp ${shared_sources})
set(features "${CSE_ROOT}/tests/native/cse_features")
add_executable(join_tests join_tests.cpp ${shared_sources} "${CSE_CLIENT_ENGINE}/cse_client_features.cpp"
    "${CSE_CLIENT_ENGINE}/cse_client_messages.cpp" "${CSE_ROOT}/src/public/cse_messages.cpp"
    "${features}/test_feature_table.cpp" "${CSE_ROOT}/src/public/interface.cpp")
target_link_libraries(join_tests PRIVATE ${CMAKE_DL_LIBS})
target_compile_definitions(client_messages_tests PRIVATE "CSE_DELTA_TABLE=\"${staged}/dist/delta.lst\"")
foreach(target client_messages_tests join_tests)
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
    target_include_directories(${target} SYSTEM PRIVATE "${CSE_CLIENT_ENGINE}" "${CSE_ROOT}/src/common"
        "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/cl_dll"
        "${CSE_ROOT}/src/utils/vgui/include" "${CSE_ROOT}/src/external/SDL3/include")
    if(MSVC)
        target_compile_definitions(${target} PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
        target_compile_options(${target} PRIVATE /W3 /EHsc /fp:precise)
    else()
        target_compile_definitions(${target} PRIVATE POSIX)
        if(APPLE)
            target_compile_definitions(${target} PRIVATE OSX)
        endif()
        target_compile_options(${target} PRIVATE -Wall -Wno-write-strings -Wno-invalid-offsetof
            -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
        # Makes a read of an uninitialized local fail every time.
        check_cxx_compiler_flag(-ftrivial-auto-var-init=pattern CSE_HAS_PATTERN_LOCALS)
        if(CSE_HAS_PATTERN_LOCALS)
            target_compile_options(${target} PRIVATE -ftrivial-auto-var-init=pattern)
        endif()
        if(CSE_CLIENT_SANITIZERS)
            target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
            target_link_options(${target} PRIVATE -fsanitize=address,undefined)
        endif()
    endif()
endforeach()

enable_testing()
foreach(case entity-count entity-numbers entity-offset entity-truncated missing-descriptions usercmd-description
        cs-delta-table sounds kept-text userinfo pings director light-style server-info server-features
        feature-commands extra-info events resource-batch reserved-download reserved-map startup-sequence consistency
        player-hulls player-index entity-hulls text-message demo-title demo-copy
        parse-file parse-line startup-timings command-flags)
    add_test(NAME ${case} COMMAND client_messages_tests ${case})
    set_tests_properties(${case} PROPERTIES TIMEOUT 20)
endforeach()
foreach(case report no-report viewers reconnect map-change http-download)
    add_test(NAME join-${case} COMMAND join_tests ${case})
    set_tests_properties(join-${case} PROPERTIES TIMEOUT 20)
endforeach()

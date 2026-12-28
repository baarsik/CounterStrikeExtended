cmake_minimum_required(VERSION 3.25)
project(CseServerHardening LANGUAGES CXX)
include(CheckCXXCompilerFlag)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_SERVER_ENGINE "${CSE_ROOT}/src/engine" CACHE PATH "Current or reference engine source directory")
option(CSE_SERVER_SANITIZERS "Instrument the server functions with ASan and UBSan" OFF)

set(sources common.cpp cvar.cpp host_cmd.cpp info.cpp keys.cpp net_ws.cpp pr_cmds.cpp sv_log.cpp sv_main.cpp
    sv_upld.cpp sv_user.cpp tmessage.cpp world.cpp)
list(TRANSFORM sources PREPEND "${CSE_SERVER_ENGINE}/")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${sources} extract.py)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${CSE_SERVER_ENGINE}" "${CMAKE_CURRENT_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)

add_executable(server_hardening_tests server_tests.cpp engine.cpp info.cpp "${CSE_SERVER_ENGINE}/unicode_strtools.cpp")
target_compile_features(server_hardening_tests PRIVATE cxx_std_17)
target_compile_definitions(server_hardening_tests PRIVATE CSE_DEDICATED_ENGINE)
target_include_directories(server_hardening_tests PRIVATE "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(server_hardening_tests SYSTEM PRIVATE "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/common"
    "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/cl_dll"
    "${CSE_ROOT}/src/utils/vgui/include" "${CSE_ROOT}/src/external/SDL3/include")
if(MSVC)
    target_compile_definitions(server_hardening_tests PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(server_hardening_tests PRIVATE /W3 /EHsc /fp:precise)
else()
    target_compile_definitions(server_hardening_tests PRIVATE POSIX)
    if(APPLE)
        target_compile_definitions(server_hardening_tests PRIVATE OSX)
    endif()
    target_compile_options(server_hardening_tests PRIVATE -Wall -Wno-write-strings -Wno-invalid-offsetof
        -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
    # Makes a read of an uninitialized local fail every time.
    check_cxx_compiler_flag(-ftrivial-auto-var-init=pattern CSE_HAS_PATTERN_LOCALS)
    if(CSE_HAS_PATTERN_LOCALS)
        target_compile_options(server_hardening_tests PRIVATE -ftrivial-auto-var-init=pattern)
    endif()
    if(CSE_SERVER_SANITIZERS)
        target_compile_options(server_hardening_tests PRIVATE -fsanitize=address,undefined -fno-sanitize-recover=all)
        target_link_options(server_hardening_tests PRIVATE -fsanitize=address,undefined)
    endif()
endif()

enable_testing()
foreach(case voice reply-overflow messages-after-drop empty-move rcon rcon-failures challenge connect-bad-ticket
        connect-many-unfinished connect-steam-refuses connect-accepted player-hash spawn names resource-lists generic-resources
        broadcast-command filter reliable-datagram user-messages light-styles bot-queries multicast pause status
        server-say empty-hull config-values key-bindings logo-download command-flags full-datagram
        full-spectator-datagram ambient-sound set-view spawn-view
        update-rate update-rate-stall lost-moves skipped-moves skipped-moves-with-backups long-gap single-player-moves
        serverinfo-size)
    add_test(NAME ${case} COMMAND server_hardening_tests ${case})
endforeach()

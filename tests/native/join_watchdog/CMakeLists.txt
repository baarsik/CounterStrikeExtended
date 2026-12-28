cmake_minimum_required(VERSION 3.25)
project(CseJoinWatchdogTests LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_CLIENT_SOURCE "${CSE_ROOT}/src/engine/cl_main.cpp" CACHE FILEPATH "Current or changed client source")
set(CSE_HOST_SOURCE "${CSE_ROOT}/src/engine/host_cmd.cpp" CACHE FILEPATH "Current or changed host command source")
enable_testing()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CSE_CLIENT_SOURCE}" "${CSE_HOST_SOURCE}"
    extract.py)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${CSE_CLIENT_SOURCE}" "${CSE_HOST_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}/client_wiring.inc"
    COMMAND_ERROR_IS_FATAL ANY)

foreach(name policy_tests client_tests)
    add_executable(join_watchdog_${name} ${name}.cpp)
    target_compile_features(join_watchdog_${name} PRIVATE cxx_std_17)
    target_include_directories(join_watchdog_${name} PRIVATE "${CSE_ROOT}/src/engine" "${CMAKE_CURRENT_BINARY_DIR}")
    if(MSVC)
        target_compile_definitions(join_watchdog_${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
        target_compile_options(join_watchdog_${name} PRIVATE /W3 /EHsc)
    else()
        target_compile_options(join_watchdog_${name} PRIVATE -Wall -Wextra -Werror)
    endif()
endforeach()

foreach(case normal-join slow-download slow-frames silent-server repeated-request pending-request reconnect
    retries-exhausted new-join restart idle)
    add_test(NAME join-watchdog-${case} COMMAND join_watchdog_policy_tests ${case})
endforeach()
foreach(case requests progress completed-transfers exclusions silent-server reconnect give-up host-reconnect
    map-change-then-connect)
    add_test(NAME join-client-${case} COMMAND join_watchdog_client_tests ${case})
endforeach()

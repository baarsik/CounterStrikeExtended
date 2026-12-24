cmake_minimum_required(VERSION 3.25)
project(CseAutomation LANGUAGES CXX)

get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_executable(automation_tests
    automation_tests.cpp
    "${CSE_ROOT}/src/engine/automation/step_queue.cpp")
target_compile_features(automation_tests PRIVATE cxx_std_17)
target_include_directories(automation_tests PRIVATE "${CSE_ROOT}/src/engine/automation")
if(MSVC)
    target_compile_options(automation_tests PRIVATE /W4 /WX /utf-8)
else()
    target_compile_options(automation_tests PRIVATE -Wall -Wextra -Werror)
endif()

enable_testing()
add_test(NAME automation-queue-and-json COMMAND automation_tests)

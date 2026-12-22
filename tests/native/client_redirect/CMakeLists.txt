cmake_minimum_required(VERSION 3.25)
project(CseClientRedirect LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_CLIENT_SOURCE "${CSE_ROOT}/src/engine/cl_main.cpp" CACHE FILEPATH "Current or reference client source")

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CSE_CLIENT_SOURCE}" extract.py)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${CSE_CLIENT_SOURCE}" "${CMAKE_CURRENT_BINARY_DIR}/redirect.inc" COMMAND_ERROR_IS_FATAL ANY)

add_executable(client_redirect_tests redirect_tests.cpp)
target_compile_features(client_redirect_tests PRIVATE cxx_std_17)
target_include_directories(client_redirect_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
if(MSVC)
    target_compile_definitions(client_redirect_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(client_redirect_tests PRIVATE /W3 /EHsc)
else()
    target_compile_options(client_redirect_tests PRIVATE -Wall -Wextra -Werror)
endif()

enable_testing()
add_test(NAME redirect COMMAND client_redirect_tests)

cmake_minimum_required(VERSION 3.25)
project(CseHeadless LANGUAGES CXX)

get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
add_executable(headless_tests headless_tests.cpp)
target_compile_features(headless_tests PRIVATE cxx_std_17)
target_include_directories(headless_tests PRIVATE
    "${CSE_ROOT}/src/engine"
    "${CSE_ROOT}/src/external/SDL3/include")
if(MSVC)
    target_compile_options(headless_tests PRIVATE /W4 /WX)
else()
    target_compile_options(headless_tests PRIVATE -Wall -Wextra -Werror)
endif()

enable_testing()
add_test(NAME headless-start-and-input COMMAND headless_tests)

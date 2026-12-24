cmake_minimum_required(VERSION 3.25)
project(CsePreferenceDirectory LANGUAGES CXX)

add_executable(preference_directory_tests preference_directory_tests.cpp)
# The settings store that includes the header is built as C++14 by its own fixture.
target_compile_features(preference_directory_tests PRIVATE cxx_std_14)
if(APPLE)
    find_library(COREFOUNDATION_FRAMEWORK CoreFoundation REQUIRED)
    target_link_libraries(preference_directory_tests PRIVATE ${COREFOUNDATION_FRAMEWORK})
endif()
if(MSVC)
    target_compile_options(preference_directory_tests PRIVATE /W4 /WX)
    target_compile_definitions(preference_directory_tests PRIVATE _CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(preference_directory_tests PRIVATE -Wall -Wextra -Werror)
endif()

enable_testing()
add_test(NAME preference-directory
    COMMAND preference_directory_tests "${CMAKE_CURRENT_BINARY_DIR}/fixture")

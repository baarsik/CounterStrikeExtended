cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0091 NEW)
project(CseFeatureFileTests LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_PUBLIC "${CSE_ROOT}/src/public")
include("${CSE_ROOT}/cmake/YyjsonDependency.cmake")

enable_testing()
function(feature_file_test name)
    add_executable(${name} "${name}_tests.cpp" ${ARGN})
    target_compile_features(${name} PRIVATE cxx_std_17)
    target_include_directories(${name} PRIVATE "${CSE_PUBLIC}")
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4 /WX /UNDEBUG)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra -Werror -UNDEBUG)
    endif()
    add_test(NAME ${name} COMMAND ${name})
endfunction()

feature_file_test(fog "${CSE_PUBLIC}/cse_fog.cpp")
foreach(name reading decision)
    feature_file_test(${name} ../cse_features/test_feature_table.cpp "${CSE_PUBLIC}/cse_feature_file.cpp"
        "${CSE_PUBLIC}/cse_features.cpp" "${CSE_PUBLIC}/cse_fog.cpp")
    cse_link_feature_file(${name})
endforeach()

# The client library and the options page include only this header.
feature_file_test(client_api)

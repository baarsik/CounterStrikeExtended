cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzCseFeatureFile LANGUAGES CXX)
include("${CSE_ROOT}/cmake/YyjsonDependency.cmake")
set(public "${CSE_ROOT}/src/public")
cse_add_fuzzer(feature_file_fuzzer 100000 feature_file_fuzzer.cpp
    "${CSE_ROOT}/tests/native/cse_features/test_feature_table.cpp" "${public}/cse_feature_file.cpp"
    "${public}/cse_features.cpp" "${public}/cse_fog.cpp")
target_include_directories(feature_file_fuzzer PRIVATE "${public}")
cse_link_feature_file(feature_file_fuzzer)

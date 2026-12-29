cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzCsePolicy LANGUAGES CXX)
cse_add_fuzzer(policy_fuzzer 200000 policy_fuzzer.cpp "${CSE_ROOT}/src/public/cse_features.cpp"
    "${CSE_ROOT}/src/public/cse_fog.cpp")
target_include_directories(policy_fuzzer PRIVATE "${CSE_ROOT}/src/public")

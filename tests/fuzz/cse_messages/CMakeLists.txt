cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzCseMessages LANGUAGES CXX)
foreach(name receiving sending)
    cse_add_fuzzer(${name}_fuzzer 50000 ${name}_fuzzer.cpp "${CSE_ROOT}/src/public/cse_messages.cpp"
        "${CSE_ROOT}/src/public/cse_features.cpp")
    target_include_directories(${name}_fuzzer PRIVATE "${CSE_ROOT}/src/public")
endforeach()

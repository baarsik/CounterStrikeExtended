cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzTextureWads LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set(extract "${CMAKE_CURRENT_LIST_DIR}/../maps/extract_functions.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}" "${engine}/common.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/strings.inc"
    "${engine}/common.cpp" "line:^static constexpr .* (STRING_NOT_EQUAL|CASE_INSENSITIVE_COMPARE_LIMIT) ="
    Q_CompareIgnoreCase Q_strcpy Q_strncpy Q_strcat Q_strlen Q_strcmp Q_strncmp Q_strncasecmp Q_strcasecmp Q_strstr
    COM_FileBase_s COMMAND_ERROR_IS_FATAL ANY)

cse_add_fuzzer(texture_wads_fuzzer 800000 texture_wads_fuzzer.cpp)
target_include_directories(texture_wads_fuzzer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${engine}"
    "${CSE_ROOT}/src/common" "${CSE_ROOT}/src/cl_dll" "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared")
target_compile_definitions(texture_wads_fuzzer PRIVATE CSE_DEDICATED_ENGINE)
if(MSVC)
    target_compile_options(texture_wads_fuzzer PRIVATE /w)
else()
    target_compile_options(texture_wads_fuzzer PRIVATE -include "${CSE_ROOT}/src/public/cse_posix_crt.h" -w)
endif()

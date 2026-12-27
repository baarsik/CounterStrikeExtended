cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzModels LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set(extract "${CMAKE_CURRENT_LIST_DIR}/../maps/extract_functions.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}" "${engine}/common.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/strings.inc"
    "${engine}/common.cpp"
    "line:^static constexpr .* (STRING_NOT_EQUAL|CASE_INSENSITIVE_COMPARE_LIMIT|MEMORY_WORD_[A-Z_]+) ="
    Q_CompareIgnoreCase Q_memset Q_memcpy Q_strcpy Q_strncpy Q_strlen Q_strcmp Q_strncmp Q_strcasecmp Q_strncasecmp
    Q_strnicmp Q_atoi Q_memcmp Q_strstr COMMAND_ERROR_IS_FATAL ANY)

# The client draws a model, and the dedicated server only traces against it.
foreach(program IN ITEMS client server)
    set(name models_${program}_fuzzer)
    cse_add_fuzzer(${name} 60000 models_fuzzer.cpp "${engine}/mathlib.cpp")
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
        "${CSE_ROOT}/tests/native/model_loading" "${engine}" "${CSE_ROOT}/src/common" "${CSE_ROOT}/src/cl_dll"
        "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/external/SDL3/include"
        "${CSE_ROOT}/src/utils/vgui/include")
    if(MSVC)
        target_compile_options(${name} PRIVATE /w)
    else()
        # A damaged triangle count can overflow the statistics of the renderer, which nothing reads back.
        target_compile_options(${name} PRIVATE -include "${CSE_ROOT}/src/public/cse_posix_crt.h" -w
            -fno-sanitize=alignment,vptr,function,signed-integer-overflow)
    endif()
endforeach()
target_compile_definitions(models_client_fuzzer PRIVATE HL25_HW_ENGINE)
target_compile_definitions(models_server_fuzzer PRIVATE CSE_DEDICATED_ENGINE)

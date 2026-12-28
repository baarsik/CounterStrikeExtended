cmake_minimum_required(VERSION 3.25)
project(CseNetApiQueries LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_NET_API_SOURCE "${CSE_ROOT}/src/engine/net_api.cpp" CACHE FILEPATH "Current or reference query source")
option(CSE_NET_API_SANITIZERS "Instrument the query source with ASan and UBSan" OFF)

add_executable(net_api_queries_tests query_tests.cpp engine_bindings.cpp "${CSE_NET_API_SOURCE}"
    "${CSE_ROOT}/src/engine/info.cpp" "${CSE_ROOT}/src/engine/unicode_strtools.cpp")
target_compile_features(net_api_queries_tests PRIVATE cxx_std_17)
target_include_directories(net_api_queries_tests PRIVATE "${CMAKE_CURRENT_LIST_DIR}")
target_include_directories(net_api_queries_tests SYSTEM PRIVATE "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/common"
    "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/cl_dll"
    "${CSE_ROOT}/src/utils/vgui/include")
if(MSVC)
    target_compile_definitions(net_api_queries_tests PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(net_api_queries_tests PRIVATE /W3 /EHsc)
else()
    target_compile_definitions(net_api_queries_tests PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
    target_compile_options(net_api_queries_tests PRIVATE -Wall -Wno-write-strings
        -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
    if(CSE_NET_API_SANITIZERS)
        target_compile_options(net_api_queries_tests PRIVATE -fsanitize=address,undefined
            -fno-sanitize-recover=all -fno-omit-frame-pointer)
        target_link_options(net_api_queries_tests PRIVATE -fsanitize=address,undefined)
    endif()
endif()

enable_testing()
foreach(case responses server-list multiple-responses timeouts timeout-cancel-self timeout-cancel-all
        timeout-cancel-other timeout-send timeout-resend-cancel timeout-shutdown response-cancel-self
        response-cancel-all response-cancel-other response-send response-shutdown reused-address
        reused-address-multiple list-cancel-self list-cancel-all list-resend)
    add_test(NAME ${case} COMMAND net_api_queries_tests ${case})
    set_tests_properties(${case} PROPERTIES TIMEOUT 20)
endforeach()

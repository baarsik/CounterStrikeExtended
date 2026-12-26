cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzHltvStreams LANGUAGES C CXX)
include("${CSE_ROOT}/cmake/TargetPlatform.cmake")
find_package(BZip2 REQUIRED)
set(CSE_SDK_DIR "${CSE_ROOT}/src")
set(suite "${CSE_ROOT}/tests/native/hltv_streams")

# Never built: it only receives the sources of the proxy core.
add_library(hltv_core OBJECT EXCLUDE_FROM_ALL)
include("${CSE_ROOT}/cmake/targets/hltv_core/Sources.cmake")
get_target_property(core hltv_core SOURCES)
cse_add_fuzzer(hltv_streams_fuzzer 12000 hltv_streams_fuzzer.cpp "${suite}/harness.cpp"
    "${CSE_SDK_DIR}/HLTV/Director/Director.cpp" ${core})
# The director shakes its choices a little; the same input must always do the same.
set_property(SOURCE "${CSE_SDK_DIR}/HLTV/Director/Director.cpp" PROPERTY COMPILE_DEFINITIONS RandomFloat=LowestFloat)
target_link_libraries(hltv_streams_fuzzer PRIVATE BZip2::BZip2)
target_include_directories(hltv_streams_fuzzer PRIVATE
    "${suite}"
    "${CSE_SDK_DIR}/HLTV/Core/private"
    "${CSE_SDK_DIR}/HLTV/Core/private/public"
    "${CSE_SDK_DIR}/HLTV/Core/private/common"
    "${CSE_SDK_DIR}/HLTV/common"
    "${CSE_SDK_DIR}/HLTV/Director"
    "${CSE_SDK_DIR}/launcher/public"
    "${CSE_SDK_DIR}")
target_compile_definitions(hltv_streams_fuzzer PRIVATE NOMINMAX _USRDLL)
if(MSVC)
    target_compile_definitions(hltv_streams_fuzzer PRIVATE _WINDOWS _WINSOCK_DEPRECATED_NO_WARNINGS _USE_MATH_DEFINES)
    target_link_libraries(hltv_streams_fuzzer PRIVATE ws2_32.lib)
    target_link_options(hltv_streams_fuzzer PRIVATE /STACK:8388608)
else()
    # The proxy relays resource types it does not know, so an enumeration can hold any number.
    target_compile_options(hltv_streams_fuzzer PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"" -w
        -fno-sanitize=enum,vptr)
endif()

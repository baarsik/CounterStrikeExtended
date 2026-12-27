cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzDemoPlayer LANGUAGES C CXX)
include("${CSE_ROOT}/cmake/TargetPlatform.cmake")
find_package(BZip2 REQUIRED)
set(CSE_SDK_DIR "${CSE_ROOT}/src")
set(suite "${CSE_ROOT}/tests/native/hltv_streams")
set(core_includes
    "${suite}"
    "${CSE_SDK_DIR}/HLTV/Core/private"
    "${CSE_SDK_DIR}/HLTV/Core/private/public"
    "${CSE_SDK_DIR}/HLTV/Core/private/common"
    "${CSE_SDK_DIR}/HLTV/common"
    "${CSE_SDK_DIR}/launcher/public"
    "${CSE_SDK_DIR}")

# The player and the core have different classes with the same names, so the core is an image of its own, as in the game
# client. Its hidden symbols keep the two apart.
add_library(hltv_core SHARED core_exports.cpp)
include("${CSE_ROOT}/cmake/targets/hltv_core/Sources.cmake")
get_target_property(core hltv_core SOURCES)
list(FILTER core EXCLUDE REGEX "/private/common/BaseSystemModule\\.cpp$")
set_target_properties(hltv_core PROPERTIES SOURCES "${core}"
    CXX_VISIBILITY_PRESET hidden VISIBILITY_INLINES_HIDDEN ON)
target_link_libraries(hltv_core PRIVATE BZip2::BZip2)

# The structures in the records of the suite are those of the core.
add_library(harness OBJECT "${suite}/harness.cpp")
foreach(target hltv_core harness)
    target_include_directories(${target} PRIVATE ${core_includes})
endforeach()

# Never built: it only receives the sources of the player.
add_library(demoplayer OBJECT EXCLUDE_FROM_ALL)
include("${CSE_ROOT}/cmake/targets/demoplayer/Sources.cmake")
get_target_property(player demoplayer SOURCES)
list(FILTER player EXCLUDE REGEX "/private/common/BaseSystemModule\\.cpp$")
cse_add_fuzzer(demo_player_fuzzer 9000 demo_player_fuzzer.cpp ${player} $<TARGET_OBJECTS:harness>)
target_link_libraries(demo_player_fuzzer PRIVATE hltv_core)
target_include_directories(demo_player_fuzzer PRIVATE
    "${suite}"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/common"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/public"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/public/steam"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/common")

foreach(target hltv_core harness demo_player_fuzzer)
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_compile_definitions(${target} PRIVATE NOMINMAX _USRDLL)
    if(MSVC)
        target_compile_definitions(${target} PRIVATE WIN32 _WINDOWS _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS
            _WINSOCK_DEPRECATED_NO_WARNINGS _USE_MATH_DEFINES)
        target_compile_options(${target} PRIVATE /W3 /EHsc)
        target_link_libraries(${target} PRIVATE ws2_32.lib)
        target_link_options(${target} PRIVATE /STACK:8388608)
    else()
        target_compile_definitions(${target} PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
        # The proxy relays resource types it does not know, so an enumeration can hold any number.
        target_compile_options(${target} PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"" -g -w
            -fno-sanitize=enum,vptr)
    endif()
endforeach()
if(CSE_FUZZ_ENGINE)
    # The engine in the program counts what the core reaches.
    target_compile_options(hltv_core PRIVATE -fsanitize=fuzzer-no-link)
    set_target_properties(demo_player_fuzzer PROPERTIES ENABLE_EXPORTS ON)
    if(APPLE)
        target_link_options(hltv_core PRIVATE -undefined dynamic_lookup)
    endif()
endif()

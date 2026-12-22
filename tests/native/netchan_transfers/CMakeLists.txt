cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseNetchanTransfers LANGUAGES C CXX)
include("${CSE_ROOT}/cmake/TargetPlatform.cmake")
include("${CSE_ROOT}/cmake/NativeThirdParty.cmake")
cse_load_native_third_party()
option(CSE_NETCHAN_TRANSFER_SANITIZERS "Instrument the complete network channel source" OFF)
set(CSE_NETCHAN_SOURCE "${CSE_ROOT}/src/engine/net_chan.cpp" CACHE FILEPATH "Network channel source to compile")

add_executable(netchan_transfer_tests transfer_tests.cpp engine_bindings.cpp "${CSE_NETCHAN_SOURCE}")
target_link_libraries(netchan_transfer_tests PRIVATE BZip2::BZip2)
target_compile_features(netchan_transfer_tests PRIVATE cxx_std_17)
target_include_directories(netchan_transfer_tests PRIVATE
    "${CSE_ROOT}/src/engine"
    "${CSE_ROOT}/src/common"
    "${CSE_ROOT}/src/cl_dll"
    "${CSE_ROOT}/src/public"
    "${CSE_ROOT}/src/pm_shared"
    "${CSE_ROOT}/src/utils/vgui/include"
    "${CMAKE_CURRENT_LIST_DIR}")
if(MSVC)
    target_compile_definitions(netchan_transfer_tests PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(netchan_transfer_tests PRIVATE /W3 /EHsc
        "$<$<CONFIG:Release>:/O2>" "$<$<CONFIG:Debug>:/Od>")
else()
    target_compile_definitions(netchan_transfer_tests PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
    target_compile_options(netchan_transfer_tests PRIVATE -Wall -Wextra -Wno-writable-strings
        -Wno-missing-field-initializers -include "${CSE_ROOT}/src/public/cse_posix_crt.h"
        "$<$<CONFIG:Release>:-O2>" "$<$<CONFIG:Debug>:-O1>" "$<$<CONFIG:Debug>:-g>")
    if(CSE_NETCHAN_TRANSFER_SANITIZERS)
        target_compile_options(netchan_transfer_tests PRIVATE -fsanitize=address,undefined
            -fno-sanitize-recover=all -fno-omit-frame-pointer)
        target_link_options(netchan_transfer_tests PRIVATE -fsanitize=address,undefined)
    endif()
endif()

enable_testing()
add_test(NAME netchan-transfers COMMAND netchan_transfer_tests)
set_tests_properties(netchan-transfers PROPERTIES TIMEOUT 60)

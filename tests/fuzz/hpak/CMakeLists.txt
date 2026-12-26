cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzHpak LANGUAGES CXX)
set(source "${CSE_ROOT}/src")
cse_add_fuzzer(hpak_fuzzer 38000 hpak_fuzzer.cpp "${source}/engine/hashpak.cpp" "${source}/engine/crc.cpp")
target_include_directories(hpak_fuzzer PRIVATE "${CSE_ROOT}/tests/native/hpak_records" "${source}/engine"
    "${source}/common" "${source}/cl_dll" "${source}/public" "${source}/pm_shared" "${source}/utils/vgui/include")
if(MSVC)
    target_compile_options(hpak_fuzzer PRIVATE /Gy /Gw)
    target_link_options(hpak_fuzzer PRIVATE /OPT:REF)
else()
    target_compile_options(hpak_fuzzer PRIVATE -ffunction-sections -fdata-sections
        -include "${source}/public/cse_posix_crt.h")
    # crc.cpp also hashes game files, which this test does not link.
    target_link_options(hpak_fuzzer PRIVATE
        "$<IF:$<PLATFORM_ID:Darwin>,-Wl$<COMMA>-dead_strip,-Wl$<COMMA>--gc-sections>")
endif()

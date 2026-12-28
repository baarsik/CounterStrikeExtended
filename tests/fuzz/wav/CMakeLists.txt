cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzWav LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(source "${CSE_ROOT}/src")
set(helpers "${CSE_ROOT}/tests/native/wav_loading/extract_helpers.py")
set(player "${CMAKE_CURRENT_LIST_DIR}/extract_player.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${helpers}" "${player}"
    "${source}/engine/common.cpp" "${source}/engine/snd_mix.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${helpers}" "${source}/engine"
    "${CMAKE_CURRENT_BINARY_DIR}/owned_helpers.inc" COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${player}" "${source}/engine/snd_mix.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/player.inc" COMMAND_ERROR_IS_FATAL ANY)
cse_add_fuzzer(wav_fuzzer 5000 wav_fuzzer.cpp "${source}/engine/snd_mem.cpp")
target_include_directories(wav_fuzzer PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${source}/engine" "${source}/common"
    "${source}/public" "${source}/pm_shared" "${source}/cl_dll" "${source}/utils/vgui/include")
if(NOT MSVC)
    target_compile_options(wav_fuzzer PRIVATE -include "${source}/public/cse_posix_crt.h")
endif()

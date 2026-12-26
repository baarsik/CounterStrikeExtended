cmake_minimum_required(VERSION 3.25)
project(CseVoiceViewEntity LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    extract.py "${engine}/cl_parsefn.cpp" "${engine}/snd_dma.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${engine}" "${CMAKE_CURRENT_BINARY_DIR}/actual_functions.inc" COMMAND_ERROR_IS_FATAL ANY)

add_executable(voice_view_entity_tests voice_tests.cpp "${engine}/voice_sound_engine_interface.cpp")
target_compile_features(voice_view_entity_tests PRIVATE cxx_std_17)
target_include_directories(voice_view_entity_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(voice_view_entity_tests SYSTEM PRIVATE "${engine}" "${CSE_ROOT}/src/common"
    "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared" "${CSE_ROOT}/src/cl_dll"
    "${CSE_ROOT}/src/utils/vgui/include")
if(MSVC)
    target_compile_definitions(voice_view_entity_tests PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    target_compile_options(voice_view_entity_tests PRIVATE /W3 /EHsc)
else()
    target_compile_definitions(voice_view_entity_tests PRIVATE POSIX)
    if(APPLE)
        target_compile_definitions(voice_view_entity_tests PRIVATE OSX)
    endif()
    target_compile_options(voice_view_entity_tests PRIVATE -Wall -Wno-write-strings
        -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
endif()
enable_testing()
add_test(NAME voice-view-entity COMMAND voice_view_entity_tests)

cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzSprites LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set(extract "${CMAKE_CURRENT_LIST_DIR}/../maps/extract_functions.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}")

function(extract_functions output source)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${engine}/${source}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/${output}"
        "${engine}/${source}" ${ARGN} COMMAND_ERROR_IS_FATAL ANY)
endfunction()

set(loader Mod_LoadSpriteFrame Mod_LoadSpriteGroup Mod_LoadSpriteModel)
extract_functions(client_sprites.inc gl_model.cpp LoadSpriteFrame ${loader})
extract_functions(server_sprites.inc model.cpp ${loader})
extract_functions(sprite_frame.inc cl_tent.cpp R_GetSpriteFrame)

# The client uploads the pixels of a sprite, and the dedicated server keeps them.
foreach(program IN ITEMS client server)
    set(name sprites_${program}_fuzzer)
    cse_add_fuzzer(${name} 300000 sprites_fuzzer.cpp)
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${engine}" "${CSE_ROOT}/src/common"
        "${CSE_ROOT}/src/cl_dll" "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared"
        "${CSE_ROOT}/src/external/SDL3/include" "${CSE_ROOT}/src/utils/vgui/include")
    if(MSVC)
        target_compile_options(${name} PRIVATE /w)
    else()
        target_compile_options(${name} PRIVATE -include "${CSE_ROOT}/src/public/cse_posix_crt.h" -w)
    endif()
endforeach()
target_compile_definitions(sprites_client_fuzzer PRIVATE HL25_HW_ENGINE)
target_compile_definitions(sprites_server_fuzzer PRIVATE CSE_DEDICATED_ENGINE)

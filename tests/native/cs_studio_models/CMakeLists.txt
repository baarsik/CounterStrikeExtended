cmake_minimum_required(VERSION 3.25)
project(CseCsStudioModels LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
if(NOT APPLE)
    message(FATAL_ERROR "This fixture compiles the client renderer with the macOS client definitions")
endif()
option(CSE_STUDIO_MODELS_SANITIZERS "Instrument the studio model fixture" ON)
set(client "${CSE_ROOT}/src/cstrike/cl_dll")
add_executable(cs_studio_models renderer_tests.cpp
    "${client}/StudioModelRenderer.cpp"
    "${client}/GameStudioModelRenderer.cpp"
    "${client}/studio_util.cpp")
target_compile_features(cs_studio_models PRIVATE cxx_std_17)
target_compile_definitions(cs_studio_models PRIVATE CLIENT_DLL CLIENT_WEAPONS HL_DLL OSX POSIX
    CSE_OWNED_STEAM_PROVIDER=1)
target_include_directories(cs_studio_models PRIVATE
    "${CSE_ROOT}/src/cstrike/engine"
    "${CSE_ROOT}/src/cstrike/dlls"
    "${client}"
    "${CSE_ROOT}/src/cstrike/common"
    "${CSE_ROOT}/src/cstrike/pm_shared"
    "${CSE_ROOT}/src/cstrike/game_shared"
    "${CSE_ROOT}/src/cstrike/public"
    "${client}/nextclient"
    "${client}/nextclient/include"
    "${CSE_ROOT}/src/dlls"
    "${CSE_ROOT}/src/common"
    "${CSE_ROOT}/src/pm_shared"
    "${CSE_ROOT}/src/game_shared"
    "${CSE_ROOT}/src/public"
    "${CSE_ROOT}/src/engine"
    "${CSE_ROOT}/src/external/SDL3/include"
    "${CSE_ROOT}/src/external"
    "${CSE_ROOT}/src/utils/vgui/include")
target_compile_options(cs_studio_models PRIVATE -include "${CSE_ROOT}/src/public/cse_posix_crt.h" -w)
if(CSE_STUDIO_MODELS_SANITIZERS)
    # Studio files are packed, so the renderer reads some fields unaligned.
    set(sanitizers -fsanitize=address,undefined -fno-sanitize=alignment,vptr -fno-sanitize-recover=all)
    target_compile_options(cs_studio_models PRIVATE ${sanitizers} -fno-omit-frame-pointer)
    target_link_options(cs_studio_models PRIVATE ${sanitizers})
endif()
enable_testing()
foreach(scenario IN ITEMS valid full-size bone-count bone-name controller-count controller-reference motion-bone
        parent sequence-group group-file no-sequences frame-rate previous-sequence attachment-bone attachment-count
        weapon-attachments weapon-missing weapon-type player-type standing-turn)
    add_test(NAME cs-studio-models-${scenario} COMMAND cs_studio_models ${scenario})
endforeach()

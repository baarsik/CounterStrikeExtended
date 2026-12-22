cmake_minimum_required(VERSION 3.25)
project(CseHlClientHardening LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
option(CSE_HL_CLIENT_HARDENING_SANITIZERS "Enable ASan and UBSan" ON)
set(client "${CSE_ROOT}/src/cl_dll")

set(inputs
    "${client}/ammo.cpp"
    "${client}/death.cpp"
    "${client}/ev_hldm.cpp"
    "${client}/hud.h"
    "${client}/hud_servers.cpp"
    "${client}/hud_spectator.cpp"
    "${client}/vgui_ScorePanel.cpp"
    "${client}/vgui_ServerBrowser.cpp"
    "${client}/vgui_TeamFortressViewport.cpp"
    "${client}/vgui_TeamFortressViewport.h"
    "${client}/vgui_teammenu.cpp"
    "${client}/view.cpp"
    "${CSE_ROOT}/src/pm_shared/pm_shared.c")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_custom_command(
    OUTPUT "${generated}/client.inc" "${generated}/connect.inc" "${generated}/sprites.inc"
        "${generated}/team_names.inc"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py" "${CSE_ROOT}" "${generated}"
    DEPENDS extract.py ${inputs}
    VERBATIM)
add_executable(hl_client_tests client_tests.cpp "${generated}/client.inc" "${CSE_ROOT}/src/common/parsemsg.cpp")
target_include_directories(hl_client_tests PRIVATE "${generated}")
set(fixtures hl_client_tests)

# The renderer needs the client headers, which this fixture only sets up for macOS.
if(APPLE)
    add_executable(hl_renderer_tests renderer_tests.cpp
        "${client}/StudioModelRenderer.cpp"
        "${client}/GameStudioModelRenderer.cpp"
        "${CSE_ROOT}/src/game_shared/studio_util.cpp")
    target_compile_definitions(hl_renderer_tests PRIVATE CLIENT_DLL CLIENT_WEAPONS HL_DLL OSX)
    target_include_directories(hl_renderer_tests PRIVATE
        "${CSE_ROOT}/src/dlls"
        "${client}"
        "${CSE_ROOT}/src/pm_shared"
        "${CSE_ROOT}/src/engine"
        "${CSE_ROOT}/src/utils/vgui/include"
        "${CSE_ROOT}/src/game_shared"
        "${CSE_ROOT}/src/external"
        "${CSE_ROOT}/src/external/SDL3/include")
    target_compile_options(hl_renderer_tests PRIVATE -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
    list(APPEND fixtures hl_renderer_tests)
endif()

foreach(fixture IN LISTS fixtures)
    target_compile_features(${fixture} PRIVATE cxx_std_17)
    target_include_directories(${fixture} PRIVATE "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/common")
    if(MSVC)
        target_compile_definitions(${fixture} PRIVATE _CRT_SECURE_NO_WARNINGS NOMINMAX)
        target_compile_options(${fixture} PRIVATE /EHsc)
    else()
        target_compile_definitions(${fixture} PRIVATE POSIX)
        target_compile_options(${fixture} PRIVATE -w)
        if(CSE_HL_CLIENT_HARDENING_SANITIZERS)
            # Studio files are packed, so the renderer reads some fields unaligned.
            set(sanitizers -fsanitize=address,undefined -fno-sanitize=alignment,vptr -fno-sanitize-recover=all)
            target_compile_options(${fixture} PRIVATE -g ${sanitizers} -fno-omit-frame-pointer)
            target_link_options(${fixture} PRIVATE ${sanitizers})
        endif()
    endif()
endforeach()

enable_testing()
foreach(scenario IN ITEMS death-message ammo-messages tracer-count water-distance weapon-model map-chase map-entities
        follow-player teams team-names sprites level-names master-servers connect movement)
    add_test(NAME hl-client-${scenario} COMMAND hl_client_tests ${scenario})
endforeach()
if(APPLE)
    foreach(scenario IN ITEMS valid full-size bone-count bone-name controller-count controller-reference motion-bone
            parent sequence-group group-file no-sequences frame-rate previous-sequence negative-sequence
            attachment-bone attachment-count weapon-attachments weapon-missing weapon-type player-type)
        add_test(NAME hl-renderer-${scenario} COMMAND hl_renderer_tests ${scenario})
    endforeach()
endif()

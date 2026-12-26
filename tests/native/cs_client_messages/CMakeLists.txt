cmake_minimum_required(VERSION 3.25)
project(CseCsClientMessages LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
option(CSE_CLIENT_MESSAGES_SANITIZERS "Instrument the client message fixture" ON)
set(client "${CSE_ROOT}/src/cstrike/cl_dll")
set(bodies "${CMAKE_CURRENT_BINARY_DIR}/bodies.inc")
add_custom_command(OUTPUT "${bodies}"
    COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/extract_sources.py" "${CSE_ROOT}" "${bodies}"
    DEPENDS extract_sources.py
        "${client}/VGUI/counterstrikeviewport.cpp"
        "${client}/ammo.cpp"
        "${client}/ev_hldm.cpp"
        "${client}/health.cpp"
        "${client}/hud.cpp"
        "${client}/hud.h"
        "${client}/hud_msg.cpp"
        "${client}/hud_spectator.cpp"
        "${client}/hud_vgui2print.cpp"
        "${client}/saytext.cpp"
        "${CSE_ROOT}/src/cstrike/vgui2/game_controls/CreateCommandMenu.cpp"
    VERBATIM)
add_executable(cs_client_messages message_tests.cpp "${bodies}" "${CSE_ROOT}/src/cstrike/common/parsemsg.cpp")
target_compile_features(cs_client_messages PRIVATE cxx_std_17)
target_include_directories(cs_client_messages PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CSE_ROOT}/src/cstrike/common"
    "${CSE_ROOT}/src/common")
if(CSE_CLIENT_MESSAGES_SANITIZERS AND NOT MSVC)
    set(sanitizers -fsanitize=address,undefined -fno-sanitize-recover=all)
    target_compile_options(cs_client_messages PRIVATE ${sanitizers} -fno-omit-frame-pointer)
    target_link_options(cs_client_messages PRIVATE ${sanitizers})
endif()
enable_testing()
foreach(scenario IN ITEMS float hostages ammo hltv corpse weapon-sprites follow map-entity sprite-rect tracers
        wrapped-text chat-lines autobuy rebuy command-menu command-menu-custom command-menu-map team-score)
    add_test(NAME cs-client-messages-${scenario} COMMAND cs_client_messages ${scenario})
    # A parser that does not stop at the end of its input runs forever.
    set_tests_properties(cs-client-messages-${scenario} PROPERTIES TIMEOUT 10)
endforeach()

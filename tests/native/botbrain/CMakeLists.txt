cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseBotBrain LANGUAGES C CXX)
option(CSE_ENABLE_SANITIZERS "Instrument the bot brain fixture" OFF)
set(CSE_SDK_DIR "${CSE_ROOT}/src")
include("${CSE_ROOT}/cmake/targets/botbrain/Sources.cmake")
include("${CSE_ROOT}/tools/navtool/Sources.cmake")

# The public header must stay valid C so non-C++ hosts can use it.
add_library(botbrain_c_header OBJECT c_header_check.c)
target_include_directories(botbrain_c_header PRIVATE "${CSE_BOTBRAIN_INCLUDE_DIR}")

add_executable(botbrain_tests botbrain_tests.cpp ${CSE_BOTBRAIN_SOURCES})
add_executable(map_tests map_tests.cpp ${CSE_BOTBRAIN_SOURCES})
add_executable(ladder_turn_tests ladder_turn_tests.cpp ${CSE_BOTBRAIN_SOURCES})
# Demo reading and training export used by the offline converter; they build
# on the library sources.
add_executable(demo_container_tests demo_container_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
add_executable(demo_parser_tests demo_parser_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
add_executable(grenade_set_tests grenade_set_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
# What bots know of grenades from recordings.
add_executable(grenade_tables_tests grenade_tables_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
add_executable(features_tests features_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
# Held looks, against what tools/botbrain_intent.py makes of the same input (make_intent_table.py).
add_executable(intent_tests intent_tests.cpp ${CSE_BOTBRAIN_SOURCES})
# Models of version 2, against what tools/botbrain_turns.py makes of the same input (make_turn_table.py).
add_executable(turn_network_tests turn_network_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
# Which files the tools may write.
add_executable(output_check_tests output_check_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
# What bots and people did, as a spectator would see it.
add_executable(play_record_tests play_record_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
# The tool that exports the generated navigation for its viewer.
add_executable(nav_tool_tests nav_tool_tests.cpp ${CSE_NAVTOOL_SOURCES} ${CSE_BOTBRAIN_SOURCES}
  ${CSE_BOTBRAIN_DEMO_SOURCES})
target_include_directories(nav_tool_tests PRIVATE "${CSE_ROOT}/tools")
# What it learns from recordings of people.
add_executable(way_audit_tests way_audit_tests.cpp ${CSE_NAVTOOL_SOURCES} ${CSE_BOTBRAIN_SOURCES}
  ${CSE_BOTBRAIN_DEMO_SOURCES})
target_include_directories(way_audit_tests PRIVATE "${CSE_ROOT}/tools")
# Which weapons learned bots buy: the server's rules, without the server.
add_executable(weapon_choice_tests weapon_choice_tests.cpp
  "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_weapons.cpp")
# Whom their shots may hit besides an enemy.
add_executable(fire_line_tests fire_line_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_fire.cpp")
# How far rules may turn their view.
add_executable(turn_limit_tests turn_limit_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_turn.cpp")
# When one that gets nowhere is freed, and which way.
add_executable(blocked_tests blocked_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_blocked.cpp")
# When self-play charges them for standing in a teammate's way.
add_executable(beside_tests beside_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_beside.cpp")
# How long their commands last.
add_executable(command_clock_tests command_clock_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_clock.cpp")
# The log of learned bots: the server's part, without the server, and what reads it.
add_executable(bot_watch_tests bot_watch_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_watch.cpp"
  ${CSE_NAVTOOL_SOURCES} ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
target_include_directories(bot_watch_tests PRIVATE "${CSE_ROOT}/tools")
# Which bot plays and who may join: the server's rules, without the server.
add_executable(bot_type_tests bot_type_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bbot_type.cpp")
# What a server's skill lines say of a bot; the library must take whatever they give.
add_executable(skill_tests skill_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bbot_skill.cpp" ${CSE_BOTBRAIN_SOURCES})
# Where learned bots stop.
add_executable(stops_tests stops_tests.cpp ${CSE_BOTBRAIN_SOURCES})
# When they keep to their way.
add_executable(keeps_way_tests keeps_way_tests.cpp ${CSE_BOTBRAIN_SOURCES})
# That the bots of two starts of a server are not the same people.
add_executable(bot_seed_tests bot_seed_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bbot_seed.cpp")
# Which enemies ZBot overlooks under a bot that has not noticed them.
add_executable(sight_tests sight_tests.cpp "${CSE_SDK_DIR}/cstrike/regamedll/bbot_sight.cpp")
# When and where learned bots throw grenades: the server's rules, with a stand-in for the game.
add_executable(grenade_rules_tests grenade_rules_tests.cpp fake_game/fake_game.cpp
  "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_grenades.cpp"
  "${CSE_SDK_DIR}/cstrike/regamedll/bot_brain_grenade_log.cpp" ${CSE_BOTBRAIN_SOURCES})
target_include_directories(grenade_rules_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/fake_game")
# Not a test: generates navigation for real maps given on the command line.
add_executable(nav_bench nav_bench.cpp ${CSE_BOTBRAIN_SOURCES})

foreach(test_target botbrain_tests map_tests ladder_turn_tests demo_container_tests demo_parser_tests
    grenade_set_tests grenade_tables_tests features_tests intent_tests turn_network_tests
    output_check_tests play_record_tests nav_tool_tests way_audit_tests weapon_choice_tests
    fire_line_tests turn_limit_tests blocked_tests beside_tests bot_watch_tests bot_type_tests skill_tests sight_tests
    command_clock_tests bot_seed_tests grenade_rules_tests stops_tests keeps_way_tests nav_bench)
  target_compile_features(${test_target} PRIVATE cxx_std_17)
  target_include_directories(${test_target} PRIVATE "${CSE_BOTBRAIN_INCLUDE_DIR}" "${CSE_SDK_DIR}")
  if(MSVC)
    target_include_directories(${test_target} PRIVATE "${CSE_BOTBRAIN_PRIVATE_INCLUDE_DIR}")
    # The demo readers use the standard C file functions.
    target_compile_definitions(${test_target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(${test_target} PRIVATE /W4 /WX /EHsc /fp:precise
      "$<$<CONFIG:Release>:/O2>" "$<$<CONFIG:Debug>:/Od>")
  else()
    # Quoted includes only: the library's features.h must not hide glibc's <features.h>.
    target_compile_options(${test_target} PRIVATE "-iquote${CSE_BOTBRAIN_PRIVATE_INCLUDE_DIR}")
    # No fused multiply-add: features must match the runtime library's and numpy's.
    target_compile_options(${test_target} PRIVATE -Wall -Wextra -Werror -fno-exceptions -ffp-contract=off
      "$<$<CONFIG:Release>:-O2>" "$<$<CONFIG:Debug>:-O0>")
    # GCC's -Wextra counts a flag or 0 in a conditional expression as a mistake.
    target_compile_options(${test_target} PRIVATE "$<$<CXX_COMPILER_ID:GNU>:-Wno-error=extra>")
    if(CSE_ENABLE_SANITIZERS)
      target_compile_options(${test_target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
      target_link_options(${test_target} PRIVATE -fsanitize=address,undefined)
    endif()
  endif()
endforeach()

if(MSVC)
  target_compile_options(botbrain_c_header PRIVATE /W4 /WX)
else()
  target_compile_options(botbrain_c_header PRIVATE -std=c99 -Wall -Wextra -Werror -pedantic)
endif()

enable_testing()
add_test(NAME botbrain COMMAND botbrain_tests)
add_test(NAME map COMMAND map_tests)
add_test(NAME ladder_turns COMMAND ladder_turn_tests)
add_test(NAME demo_container COMMAND demo_container_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME demo_parser COMMAND demo_parser_tests)
add_test(NAME grenade_set COMMAND grenade_set_tests)
add_test(NAME grenade_tables COMMAND grenade_tables_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME features COMMAND features_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME intent COMMAND intent_tests)
add_test(NAME turn_network COMMAND turn_network_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME output_check COMMAND output_check_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME play_record COMMAND play_record_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME nav_tool COMMAND nav_tool_tests "${CMAKE_CURRENT_BINARY_DIR}" "${CSE_ROOT}/tools/navtool/viewer.html")
add_test(NAME way_audit COMMAND way_audit_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME weapon_choice COMMAND weapon_choice_tests)
add_test(NAME fire_line COMMAND fire_line_tests)
add_test(NAME turn_limit COMMAND turn_limit_tests)
add_test(NAME blocked COMMAND blocked_tests)
add_test(NAME beside COMMAND beside_tests)
add_test(NAME command_clock COMMAND command_clock_tests)
add_test(NAME bot_watch COMMAND bot_watch_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME bot_type COMMAND bot_type_tests)
add_test(NAME skill COMMAND skill_tests)
add_test(NAME bot_seed COMMAND bot_seed_tests)
add_test(NAME sight COMMAND sight_tests)
add_test(NAME grenade_rules COMMAND grenade_rules_tests)
add_test(NAME stops COMMAND stops_tests)
add_test(NAME keeps_way COMMAND keeps_way_tests)
# The logic of the viewer's page, without a browser.
find_program(CSE_NODE_EXECUTABLE NAMES node nodejs)
if(CSE_NODE_EXECUTABLE)
  add_test(NAME nav_viewer COMMAND "${CSE_NODE_EXECUTABLE}" "${CMAKE_CURRENT_SOURCE_DIR}/nav_viewer_tests.js"
    "${CSE_ROOT}/tools/navtool/viewer.html")
else()
  message(STATUS "Node.js not found: the navigation viewer's logic is not tested")
endif()

cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
project(CseHlServerHardening LANGUAGES C CXX)
set(CSE_SDK_DIR "${CSE_ROOT}/src" CACHE PATH "Source root whose Half-Life server is tested")
option(CSE_ENABLE_SANITIZERS "Instrument the server and the tests with ASan/UBSan" OFF)

# The complete server, linked to an engine made of test callbacks.
add_library(hl_server OBJECT)
include("${CSE_ROOT}/cmake/targets/hl_server/Sources.cmake")
add_executable(hl_server_hardening_tests hardening_tests.cpp)
target_link_libraries(hl_server_hardening_tests PRIVATE hl_server)

target_compile_features(hl_server PUBLIC cxx_std_17)
target_compile_definitions(hl_server PUBLIC QUIVER VOXEL QUAKE2 VALVE_DLL CLIENT_WEAPONS)
target_include_directories(hl_server PUBLIC
  "${CSE_SDK_DIR}/dlls"
  "${CSE_SDK_DIR}/common"
  "${CSE_SDK_DIR}/pm_shared"
  "${CSE_SDK_DIR}/game_shared"
  "${CSE_SDK_DIR}/public"
  "${CSE_SDK_DIR}/engine")
if(MSVC)
  target_compile_definitions(hl_server PUBLIC WIN32 _WINDOWS _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS)
  target_compile_options(hl_server PRIVATE /W0 /EHsc /MP /fp:precise)
else()
  if(APPLE)
    target_compile_definitions(hl_server PUBLIC OSX)
  endif()
  target_compile_definitions(hl_server PUBLIC POSIX)
  target_compile_options(hl_server PUBLIC "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"" -ffp-contract=off)
  target_compile_options(hl_server PRIVATE -w)
  if(CSE_ENABLE_SANITIZERS)
    # The game is a hierarchy of C callbacks: types are checked by the compiler of each engine, not here.
    set(sanitizers -fsanitize=address,undefined -fno-sanitize=vptr,function,alignment -fno-sanitize-recover=all)
    target_compile_options(hl_server PUBLIC ${sanitizers} -g -fno-omit-frame-pointer)
    target_link_options(hl_server PUBLIC ${sanitizers})
  endif()
endif()

enable_testing()
foreach(case
    say-text hud-text show-message server-text team-names team-list team-limit chat-lines spectate logo
    global-names saved-globals map-cycle sentence-groups dead-pose tank-spread
    tank-ejected-gunner tank-locked tank-no-activator transition-entities
    saved-multi-manager saved-changelevel studio-sequences studio-transitions studio-body
    crowded-node one-way-link door-link distant-link)
  add_test(NAME hl-server-${case} COMMAND hl_server_hardening_tests ${case})
endforeach()

cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseHltvStreams LANGUAGES C CXX)
include("${CSE_ROOT}/cmake/TargetPlatform.cmake")
# NetChannel.cpp compresses fragments with bzip2.
find_package(BZip2 REQUIRED)
option(CSE_HLTV_STREAMS_SANITIZERS "Enable ASan and UBSan" OFF)
set(CSE_SDK_DIR "${CSE_ROOT}/src" CACHE PATH "Production sources, or an archived copy to compare with")

# The proxy core as one executable, so that tests reach its classes directly.
add_executable(hltv_core stream_tests.cpp map_tests.cpp common_tests.cpp)
include("${CSE_ROOT}/cmake/targets/hltv_core/Sources.cmake")
set_target_properties(hltv_core PROPERTIES OUTPUT_NAME hltv_stream_tests)
target_link_libraries(hltv_core PRIVATE BZip2::BZip2)
set(core_includes
  "${CSE_SDK_DIR}/HLTV/Core/private"
  "${CSE_SDK_DIR}/HLTV/Core/private/public"
  "${CSE_SDK_DIR}/HLTV/Core/private/common"
  "${CSE_SDK_DIR}/HLTV/common"
  "${CSE_SDK_DIR}/launcher/public"
  "${CSE_SDK_DIR}")
target_include_directories(hltv_core PRIVATE ${core_includes})

# Records and messages for both executables use the structures of the core.
add_library(harness STATIC harness.cpp)
target_include_directories(harness PRIVATE ${core_includes})
target_link_libraries(hltv_core PRIVATE harness)

# The demo player finds the core in its own image, as it does in the game client.
add_library(hltv_core_image SHARED)
get_target_property(core_sources hltv_core SOURCES)
list(FILTER core_sources INCLUDE REGEX "^${CSE_SDK_DIR}/")
list(FILTER core_sources EXCLUDE REGEX "/private/common/BaseSystemModule\\.cpp$")
target_sources(hltv_core_image PRIVATE ${core_sources})
target_include_directories(hltv_core_image PRIVATE ${core_includes})
target_link_libraries(hltv_core_image PRIVATE BZip2::BZip2)
if(MSVC)
  target_link_options(hltv_core_image PRIVATE "/EXPORT:CreateInterface")
endif()

add_executable(demoplayer player_tests.cpp common_tests.cpp)
include("${CSE_ROOT}/cmake/targets/demoplayer/Sources.cmake")
set_target_properties(demoplayer PROPERTIES OUTPUT_NAME hltv_player_tests)
target_include_directories(demoplayer PRIVATE
  "${CSE_SDK_DIR}/HLTV/DemoPlayer/private"
  "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/common"
  "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common"
  "${CSE_SDK_DIR}/HLTV/DemoPlayer"
  "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/public"
  "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/public/steam"
  "${CSE_SDK_DIR}"
  "${CSE_SDK_DIR}/common")
target_link_libraries(demoplayer PRIVATE harness ${CMAKE_DL_LIBS})
add_dependencies(demoplayer hltv_core_image)
# Both images register interfaces under the same names; keep the loaded one from finding this executable's list.
target_compile_definitions(demoplayer PRIVATE InterfaceReg=PlayerInterfaceReg CreateInterface=PlayerCreateInterface)

foreach(target harness hltv_core hltv_core_image demoplayer)
  target_compile_features(${target} PRIVATE cxx_std_17)
  target_compile_definitions(${target} PRIVATE NOMINMAX _USRDLL)
  if(MSVC)
    target_compile_definitions(${target} PRIVATE WIN32 _WINDOWS _CRT_SECURE_NO_WARNINGS _CRT_NONSTDC_NO_WARNINGS
      _WINSOCK_DEPRECATED_NO_WARNINGS _USE_MATH_DEFINES)
    target_compile_options(${target} PRIVATE /W3 /EHsc)
    target_link_libraries(${target} PRIVATE ws2_32.lib)
    # The tests keep whole proxy sessions on the stack, which is 1 MB by default on Windows.
    target_link_options(${target} PRIVATE /STACK:8388608)
  else()
    target_compile_definitions(${target} PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
    target_compile_options(${target} PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"" -w)
    if(CSE_HLTV_STREAMS_SANITIZERS)
      # The wire format puts integers at unaligned offsets, and the proxy relays resource types it does not know.
      target_compile_options(${target} PRIVATE -g -fsanitize=address,undefined -fno-sanitize=alignment,enum,vptr
        -fno-sanitize-recover=all -fno-omit-frame-pointer)
      target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
  endif()
endforeach()

enable_testing()
foreach(scenario
    bits-reference bits-hostile dictionary dictionary-growth
    session session-truncated session-corrupt session-text
    feature-policy feature-policy-reset feature-policy-broadcast feature-policy-full-signon
    delta-field-count delta-field-width delta-field-offset delta-missing
    entity-count entity-number baseline-truncated ping-truncated relay-truncated temp-entity
    server-client-count server-game-directory server-level-name server-event-time server-director
    user-message-name user-message-count resource-count
    demo-truncated demo-corrupt demo-block-length demo-directory demo-record-name
    map-valid map-truncated map-corrupt map-graph map-visibility map-other-format)
  add_test(NAME "hltv-streams-${scenario}" COMMAND hltv_core "${scenario}")
endforeach()
foreach(scenario bits-reference bits-hostile dictionary dictionary-growth
    command-text command-type command-truncated file-names
    player-session player-commands player-director player-feature-policy)
  add_test(NAME "hltv-player-${scenario}" COMMAND demoplayer "${scenario}" $<TARGET_FILE:hltv_core_image>)
endforeach()
get_property(tests DIRECTORY PROPERTY TESTS)
set_tests_properties(${tests} PROPERTIES TIMEOUT 40)

cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseHltvHardening LANGUAGES C CXX)
include("${CSE_ROOT}/cmake/TargetPlatform.cmake")
include("${CSE_ROOT}/cmake/NativeThirdParty.cmake")
cse_load_native_third_party()
option(CSE_HLTV_HARDENING_SANITIZERS "Enable ASan and UBSan" OFF)

set(sources "${CSE_ROOT}/src")
add_executable(hltv_hardening_tests
  main.cpp
  channel_tests.cpp
  client_tests.cpp
  proxy_tests.cpp
  socket_tests.cpp
  text_tests.cpp
  "${sources}/common/ObjectList.cpp"
  "${sources}/common/TokenLine.cpp"
  "${sources}/common/native/BaseSystemModule.cpp"
  "${sources}/HLTV/Core/NetSocket.cpp"
  "${sources}/HLTV/Core/Network.cpp"
  "${sources}/HLTV/Core/private/common/ObjectDictionary.cpp"
  "${sources}/HLTV/Director/Director.cpp"
  "${sources}/HLTV/Proxy/DemoClient.cpp"
  "${sources}/HLTV/Proxy/FakeClient.cpp"
  "${sources}/HLTV/Proxy/Master.cpp"
  "${sources}/HLTV/Proxy/Proxy.cpp"
  "${sources}/HLTV/Proxy/ProxyClient.cpp"
  "${sources}/HLTV/Proxy/Status.cpp"
  "${sources}/HLTV/common/BaseClient.cpp"
  "${sources}/HLTV/common/BitBuffer.cpp"
  "${sources}/HLTV/common/byteorder.cpp"
  "${sources}/HLTV/common/common.cpp"
  "${sources}/HLTV/common/DemoFile.cpp"
  "${sources}/HLTV/common/DirectorCmd.cpp"
  "${sources}/HLTV/common/InfoString.cpp"
  "${sources}/HLTV/common/mathlib.cpp"
  "${sources}/HLTV/common/md5.cpp"
  "${sources}/HLTV/common/munge.cpp"
  "${sources}/HLTV/common/NetAddress.cpp"
  "${sources}/HLTV/common/NetChannel.cpp"
  "${sources}/HLTV/common/random.cpp")
target_compile_features(hltv_hardening_tests PRIVATE cxx_std_17)
target_link_libraries(hltv_hardening_tests PRIVATE BZip2::BZip2)
target_include_directories(hltv_hardening_tests PRIVATE
  "${sources}/HLTV/Core/private"
  "${sources}/HLTV/Core/private/public"
  "${sources}/HLTV/Core/private/common"
  "${sources}/HLTV/Director"
  "${sources}/HLTV/common"
  "${sources}"
  "${sources}/game_shared"
  "${sources}/public")

set_property(SOURCE main.cpp "${sources}/HLTV/Proxy/Proxy.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
  "${sources}/common")

# The socket code runs against scripted socket calls; no real socket is opened.
set(controlled_calls "${CMAKE_CURRENT_LIST_DIR}/../hltv_socket/syscalls.h")
if(MSVC)
  target_compile_definitions(hltv_hardening_tests PRIVATE WIN32 _WINDOWS NOMINMAX _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS _WINSOCK_DEPRECATED_NO_WARNINGS STEAM_API_NODLL)
  target_compile_options(hltv_hardening_tests PRIVATE /W3 /EHsc)
  target_link_libraries(hltv_hardening_tests PRIVATE ws2_32.lib)
  # MSVC encodes the access level in symbols; the tests see these two protected members as public.
  target_link_options(hltv_hardening_tests PRIVATE
    "/ALTERNATENAME:?CheckDirectorModule@Proxy@@QEAA_NXZ=?CheckDirectorModule@Proxy@@IEAA_NXZ"
    "/ALTERNATENAME:?AnalyseFrame@Director@@QEAAXPEAUframe_s@@@Z=?AnalyseFrame@Director@@IEAAXPEAUframe_s@@@Z")
  set_property(SOURCE "${sources}/HLTV/Core/NetSocket.cpp" "${sources}/HLTV/Core/Network.cpp"
    APPEND PROPERTY COMPILE_OPTIONS "/FI${controlled_calls}")
else()
  target_compile_options(hltv_hardening_tests PRIVATE "SHELL:-include \"${sources}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(hltv_hardening_tests PRIVATE OSX)
  endif()
  target_compile_definitions(hltv_hardening_tests PRIVATE POSIX NOMINMAX)
  target_compile_options(hltv_hardening_tests PRIVATE -Wall -Wno-writable-strings
    -Wno-inconsistent-missing-override -Wno-nontrivial-memcall -Wno-null-arithmetic -Wno-null-conversion
    -Wno-overloaded-virtual -Wno-unknown-pragmas -Wno-switch -Wno-missing-braces
    -Wno-unused-private-field -Wno-delete-non-abstract-non-virtual-dtor -Wno-deprecated-declarations)
  set_property(SOURCE "${sources}/HLTV/Core/NetSocket.cpp" "${sources}/HLTV/Core/Network.cpp"
    APPEND PROPERTY COMPILE_OPTIONS -include "${controlled_calls}")
  if(CSE_HLTV_HARDENING_SANITIZERS)
    # The wire format puts integers at unaligned offsets.
    target_compile_options(hltv_hardening_tests PRIVATE -g -fsanitize=address,undefined -fno-sanitize=alignment
      -fno-sanitize-recover=all -fno-omit-frame-pointer)
    target_link_options(hltv_hardening_tests PRIVATE -fsanitize=address,undefined)
  endif()
endif()

enable_testing()
foreach(scenario
    socket-split-roundtrip socket-split-offset socket-split-count socket-split-short socket-split-sender
    socket-dropped-datagram socket-queue-limit
    channel-roundtrip channel-file channel-fragment-length channel-fragment-offset channel-fragment-overlap
    channel-fragment-count channel-fragment-order channel-file-stream channel-short-packet
    channel-incompressible-file channel-long-file-name channel-source-unchanged
    client-name client-voice-length client-star-key client-state client-reconnect client-empty-command
    client-after-disconnect client-delta client-request-rate client-file-request client-voice-slot
    proxy-chat proxy-director-path proxy-challenge proxy-connect-order proxy-rcon proxy-query-rate proxy-log-source
    proxy-resource proxy-status-report proxy-user-info
    text-info-long text-info-character text-file-base text-token text-director-truncated text-director-text
    text-director-valid text-director-command text-director-player text-format text-printable)
  add_test(NAME "hltv-hardening-${scenario}" COMMAND hltv_hardening_tests "${scenario}")
  set_tests_properties("hltv-hardening-${scenario}" PROPERTIES TIMEOUT 30)
endforeach()

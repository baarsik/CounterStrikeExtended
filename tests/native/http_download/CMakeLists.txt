cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseHttpDownloadFixtures LANGUAGES CXX)
include("${CSE_ROOT}/cmake/TargetPlatform.cmake")
enable_testing()

option(CSE_HTTP_DOWNLOAD_SANITIZE "Build the fixtures with AddressSanitizer and UndefinedBehaviorSanitizer" OFF)

set(policy_source "${CSE_ROOT}/src/engine/http_download_policy.cpp")
set(client_source "${CSE_ROOT}/src/engine/http_download_steam.cpp")
set(partial_source "${CSE_ROOT}/src/engine/http_download_partial.cpp")
add_executable(http_download_policy_tests policy_tests.cpp "${policy_source}")
add_executable(http_download_partial_tests partial_tests.cpp "${partial_source}" "${policy_source}")
add_executable(http_download_client_tests client_tests.cpp "${client_source}" "${partial_source}" "${policy_source}")

# The production download path filter lives in sv_main.cpp, which cannot be built on its own;
# compile its exact body instead and reconfigure whenever that file changes.
set(sv_main_source "${CSE_ROOT}/src/engine/sv_main.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${sv_main_source}")
file(READ "${sv_main_source}" sv_main_text)
# Match the markers below in checkouts that convert line endings to CRLF
string(REPLACE "\r\n" "\n" sv_main_text "${sv_main_text}")
string(FIND "${sv_main_text}" "\nqboolean IsSafeFileToDownload( const char* filename )\n" safe_path_begin)
if(safe_path_begin EQUAL -1)
  message(FATAL_ERROR "IsSafeFileToDownload was not found in ${sv_main_source}")
endif()
math(EXPR safe_path_begin "${safe_path_begin} + 1")
string(SUBSTRING "${sv_main_text}" ${safe_path_begin} -1 safe_path_text)
string(FIND "${safe_path_text}" "\n}\n" safe_path_end)
if(safe_path_end EQUAL -1)
  message(FATAL_ERROR "The end of IsSafeFileToDownload was not found in ${sv_main_source}")
endif()
math(EXPR safe_path_end "${safe_path_end} + 3")
string(SUBSTRING "${safe_path_text}" 0 ${safe_path_end} safe_path_text)
file(CONFIGURE OUTPUT "${CMAKE_CURRENT_BINARY_DIR}/generated/is_safe_file_to_download.inc"
  CONTENT "${safe_path_text}" @ONLY)
add_executable(http_download_safe_path_tests safe_path_tests.cpp)
target_include_directories(http_download_safe_path_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/generated")

foreach(target http_download_policy_tests http_download_partial_tests http_download_client_tests
    http_download_safe_path_tests)
  target_compile_features(${target} PRIVATE cxx_std_17)
  target_include_directories(${target} PRIVATE "${CSE_ROOT}/src" "${CMAKE_CURRENT_LIST_DIR}")
  if(MSVC)
    target_compile_options(${target} PRIVATE /W4 /WX /EHsc
      "$<$<CONFIG:Release>:/O2>" "$<$<CONFIG:Debug>:/Od>")
  else()
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror
      "$<$<CONFIG:Release>:-O2>" "$<$<CONFIG:Debug>:-O0>")
    if(CSE_HTTP_DOWNLOAD_SANITIZE)
      target_compile_options(${target} PRIVATE -g -fsanitize=address,undefined -fno-sanitize-recover=all
        -fno-omit-frame-pointer)
      target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
  endif()
endforeach()

add_test(NAME native-http-download-policy COMMAND http_download_policy_tests)
add_test(NAME native-http-download-partial COMMAND http_download_partial_tests)
add_test(NAME native-http-download-client COMMAND http_download_client_tests)
add_test(NAME native-http-download-safe-path COMMAND http_download_safe_path_tests)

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
add_executable(http_download_policy_tests policy_tests.cpp "${policy_source}")
add_executable(http_download_client_tests client_tests.cpp "${client_source}" "${policy_source}")

foreach(target http_download_policy_tests http_download_client_tests)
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
add_test(NAME native-http-download-client COMMAND http_download_client_tests)

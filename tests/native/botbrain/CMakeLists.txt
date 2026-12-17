cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
include("${CSE_ROOT}/cmake/PlatformDefaults.cmake")
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseBotBrain LANGUAGES C CXX)
option(CSE_ENABLE_SANITIZERS "Instrument the bot brain fixture" OFF)
set(CSE_SDK_DIR "${CSE_ROOT}/src")
include("${CSE_ROOT}/cmake/targets/botbrain/Sources.cmake")

# The public header must stay valid C so non-C++ hosts can use it.
add_library(botbrain_c_header OBJECT c_header_check.c)
target_include_directories(botbrain_c_header PRIVATE "${CSE_BOTBRAIN_INCLUDE_DIR}")

add_executable(botbrain_tests botbrain_tests.cpp ${CSE_BOTBRAIN_SOURCES})
add_executable(map_tests map_tests.cpp ${CSE_BOTBRAIN_SOURCES})
# Demo reading and training export used by the offline converter; they build
# on the library sources.
add_executable(demo_container_tests demo_container_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
add_executable(demo_parser_tests demo_parser_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
add_executable(features_tests features_tests.cpp ${CSE_BOTBRAIN_SOURCES} ${CSE_BOTBRAIN_DEMO_SOURCES})
# Not a test: generates navigation for real maps given on the command line.
add_executable(nav_bench nav_bench.cpp ${CSE_BOTBRAIN_SOURCES})

foreach(test_target botbrain_tests map_tests demo_container_tests demo_parser_tests features_tests nav_bench)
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
add_test(NAME demo_container COMMAND demo_container_tests "${CMAKE_CURRENT_BINARY_DIR}")
add_test(NAME demo_parser COMMAND demo_parser_tests)
add_test(NAME features COMMAND features_tests "${CMAKE_CURRENT_BINARY_DIR}")

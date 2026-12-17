cmake_minimum_required(VERSION 3.25)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CMAKE_USER_MAKE_RULES_OVERRIDE "${CSE_ROOT}/cmake/MSVCDefaults.cmake")
project(CseDoubleConversion LANGUAGES CXX)
find_package(Python3 3.9 REQUIRED COMPONENTS Interpreter)
set(CSE_DOUBLE_SYSTEM_SOURCE "${CSE_ROOT}/src/vgui2/src/System.cpp" CACHE FILEPATH
  "Pinned retained Windows CSystem source")
set(CSE_DOUBLE_POLICY_ROOT "${CSE_ROOT}" CACHE PATH "Repository providing the owning VGUI2 CMake compiler policy")
option(CSE_DOUBLE_REFERENCE_ONLY "Collect the actual Windows producer before helper implementation" OFF)
option(CSE_DOUBLE_NATIVE_CAST_BASELINE "Demonstrate native casts against the measured Win32 boundary results" OFF)
option(CSE_DOUBLE_SANITIZERS "Instrument the helper and comparison fixtures" OFF)
set(CSE_DOUBLE_GOLDEN_PREFIX "" CACHE FILEPATH "Frozen measured Win32 corpus prefix")
set(generated "${CMAKE_CURRENT_BINARY_DIR}/generated")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract_reference.py"
  "${CSE_DOUBLE_SYSTEM_SOURCE}" "${CSE_DOUBLE_POLICY_ROOT}" "${generated}"
  RESULT_VARIABLE extraction_status ERROR_VARIABLE extraction_error)
if(NOT extraction_status EQUAL 0)
  message(FATAL_ERROR "Cannot pin the retained time reference: ${extraction_error}")
endif()
include("${CSE_ROOT}/tests/native/CMakeInventoryDependencies.cmake")
cse_fixture_inventory_dependencies("${CSE_DOUBLE_POLICY_ROOT}" "${CMAKE_CURRENT_LIST_DIR}/extract_reference.py"
  "${CSE_DOUBLE_SYSTEM_SOURCE}")

function(double_fixture_profile target)
  set_target_properties(${target} PROPERTIES CXX_STANDARD 14 CXX_STANDARD_REQUIRED YES CXX_EXTENSIONS NO)
  target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}" "${generated}")
  if(MSVC)
    set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
    target_compile_definitions(${target} PRIVATE WIN32 _WINDOWS _USRDLL _CRT_SECURE_NO_WARNINGS
      _CRT_NONSTDC_NO_DEPRECATE "$<$<CONFIG:Debug>:_DEBUG>")
    target_compile_options(${target} PRIVATE /W4 /WX /EHsc /fp:precise /Zi /FS /Bv
      "$<$<CONFIG:Debug>:/Od>" "$<$<CONFIG:Release>:/O2>")
  else()
    # GCC has no -ffp-model; its default model is already precise once contraction is off.
    # -ffp-model=precise turns contraction on, so -ffp-contract=off must follow it.
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror
      "$<$<CXX_COMPILER_ID:Clang,AppleClang>:-ffp-model=precise;-Wno-overriding-option>" -ffp-contract=off
      "$<$<CONFIG:Debug>:-O0>" "$<$<CONFIG:Release>:-O2>")
    if(CSE_DOUBLE_SANITIZERS)
      target_compile_options(${target} PRIVATE -fsanitize=address,undefined -fno-omit-frame-pointer)
      target_link_options(${target} PRIVATE -fsanitize=address,undefined)
    endif()
  endif()
endfunction()

if(WIN32 AND MSVC)
  add_executable(double_reference reference_runner.cpp reference_clock.cpp "${generated}/get_time_millis.cpp")
  double_fixture_profile(double_reference)
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/assembly")
  file(MAKE_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/assembly/double_reference"
    "${CMAKE_CURRENT_BINARY_DIR}/assembly/double_fp_effects")
  set_source_files_properties("${generated}/get_time_millis.cpp" PROPERTIES
    COMPILE_OPTIONS "/FAcs;/Fa${CMAKE_CURRENT_BINARY_DIR}/assembly/$<TARGET_PROPERTY:NAME>/")
endif()
if(CSE_DOUBLE_REFERENCE_ONLY)
  if(NOT TARGET double_reference)
    message(FATAL_ERROR "Reference collection requires the actual Windows/MSVC long32 profile")
  endif()
  return()
endif()

add_executable(double_boundary_tests boundary_tests.cpp)
double_fixture_profile(double_boundary_tests)
if(CSE_DOUBLE_NATIVE_CAST_BASELINE)
  target_compile_definitions(double_boundary_tests PRIVATE CSE_DOUBLE_NATIVE_CAST_BASELINE=1)
endif()
enable_testing()
add_test(NAME retained-double-boundaries COMMAND double_boundary_tests)
if(NOT CSE_DOUBLE_NATIVE_CAST_BASELINE)
  add_executable(double_fp_effects fp_effects.cpp helper_calls.cpp)
  double_fixture_profile(double_fp_effects)
  if(WIN32 AND MSVC)
    target_sources(double_fp_effects PRIVATE reference_clock.cpp "${generated}/get_time_millis.cpp")
  endif()
  add_test(NAME double-control-and-status COMMAND double_fp_effects)
  if(CSE_DOUBLE_GOLDEN_PREFIX)
    add_executable(double_corpus_tests helper_tests.cpp)
    double_fixture_profile(double_corpus_tests)
    add_test(NAME complete-double-corpus COMMAND double_corpus_tests "${CSE_DOUBLE_GOLDEN_PREFIX}"
      "${CMAKE_CURRENT_BINARY_DIR}/helper-results")
  endif()
endif()
if(CSE_DOUBLE_SANITIZERS)
  get_property(cases DIRECTORY PROPERTY TESTS)
  set_tests_properties(${cases} PROPERTIES ENVIRONMENT
    "ASAN_OPTIONS=halt_on_error=1;UBSAN_OPTIONS=halt_on_error=1:print_stacktrace=1")
endif()

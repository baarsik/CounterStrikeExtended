cmake_minimum_required(VERSION 3.25)
project(CseNightVisionTests LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
enable_testing()

add_executable(night_vision_policy_tests policy_tests.cpp)
target_compile_features(night_vision_policy_tests PRIVATE cxx_std_17)
target_include_directories(night_vision_policy_tests PRIVATE "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/engine")
if(MSVC)
  target_compile_options(night_vision_policy_tests PRIVATE /W4 /WX /EHsc)
else()
  target_compile_options(night_vision_policy_tests PRIVATE -Wall -Wextra -Werror)
endif()
foreach(case style exposure gain tone ramp vignette grain fade glow hold stay-out hold-cap adaptation sanitize slot clock
    query frame)
  add_test(NAME night-vision-policy-${case} COMMAND night_vision_policy_tests ${case})
endforeach()

# A request on its way from the client library to the engine, both as they are.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(client_source "${CSE_ROOT}/src/cstrike/cl_dll/nightvision.cpp")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS extract_client.py "${client_source}")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract_client.py" "${client_source}"
  "${CMAKE_CURRENT_BINARY_DIR}/client_night_vision.inc" COMMAND_ERROR_IS_FATAL ANY)
add_library(night_vision_engine OBJECT engine_side.cpp "${CSE_ROOT}/src/engine/night_vision.cpp"
  "${CSE_ROOT}/src/public/interface.cpp")
target_include_directories(night_vision_engine SYSTEM PRIVATE "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/common"
  "${CSE_ROOT}/src/cl_dll" "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared"
  "${CSE_ROOT}/src/utils/vgui/include" "${CSE_ROOT}/src/external/SDL3/include" "${CSE_ROOT}/src/external")
target_compile_definitions(night_vision_engine PRIVATE HL25_HW_ENGINE)
add_executable(night_vision_request_tests request_tests.cpp client_side.cpp
  $<TARGET_OBJECTS:night_vision_engine>)
target_include_directories(night_vision_request_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
  "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/engine")
target_link_libraries(night_vision_request_tests PRIVATE ${CMAKE_DL_LIBS})
foreach(target night_vision_engine night_vision_request_tests)
  target_compile_features(${target} PRIVATE cxx_std_17)
  # Engine sources as they are, and Windows names in their headers.
  if(MSVC)
    target_compile_options(${target} PRIVATE /w /EHsc)
    target_compile_definitions(${target} PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
  else()
    target_compile_options(${target} PRIVATE -w -include "${CSE_ROOT}/src/public/cse_posix_crt.h")
    target_compile_definitions(${target} PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
  endif()
endforeach()
foreach(case toggle fallback views change-style)
  add_test(NAME night-vision-request-${case} COMMAND night_vision_request_tests ${case})
endforeach()

# Real OpenGL fixture (added by the OpenGL renderer task). Requires CSE_NIGHTVISION_SDL_LIBRARY.
set(CSE_NIGHTVISION_SDL_LIBRARY "" CACHE FILEPATH "Native SDL3 shared/import library")
if(EXISTS "${CSE_NIGHTVISION_SDL_LIBRARY}")
  find_package(OpenGL REQUIRED)
  add_executable(night_vision_gl_tests gl_tests.cpp "${CSE_ROOT}/src/engine/night_vision_gl.cpp"
    "${CSE_ROOT}/src/engine/gl_effect_state.cpp")
  target_compile_features(night_vision_gl_tests PRIVATE cxx_std_17)
  target_include_directories(night_vision_gl_tests PRIVATE "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/engine"
    "${CSE_ROOT}/src/external/SDL3/include")
  target_link_libraries(night_vision_gl_tests PRIVATE "${CSE_NIGHTVISION_SDL_LIBRARY}" OpenGL::GL)
  if(MSVC)
    target_compile_options(night_vision_gl_tests PRIVATE /W4 /WX /EHsc)
  else()
    target_compile_options(night_vision_gl_tests PRIVATE -Wall -Wextra -Werror -Wno-deprecated-declarations)
  endif()
  foreach(case no-context uniform-green uniform-white monochrome adaptation fade fade-hold fade-release
      glare-green glare-white halo grain sub-rectangle state multisample resize fast-adaptation)
    add_test(NAME night-vision-gl-${case} COMMAND night_vision_gl_tests ${case})
    set_tests_properties(night-vision-gl-${case} PROPERTIES TIMEOUT 30)
  endforeach()
endif()

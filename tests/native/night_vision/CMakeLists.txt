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

cmake_minimum_required(VERSION 3.25)
project(CseSoundQualityTests LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
enable_testing()

add_executable(sound_quality_tests quality_tests.cpp)
target_compile_features(sound_quality_tests PRIVATE cxx_std_17)
target_include_directories(sound_quality_tests PRIVATE "${CSE_ROOT}/src/engine")
if(MSVC)
  target_compile_options(sound_quality_tests PRIVATE /W4 /WX /EHsc)
else()
  target_compile_options(sound_quality_tests PRIVATE -Wall -Wextra -Werror)
endif()
foreach(case cvar upsampler-passthrough upsampler-blocks upsampler-images limiter-passthrough limiter-peaks
    limiter-release resample-down resample-up resample-edges hires-delay plan switch rescale
    loop-restart sample-scale)
  add_test(NAME sound-quality-${case} COMMAND sound_quality_tests ${case})
endforeach()

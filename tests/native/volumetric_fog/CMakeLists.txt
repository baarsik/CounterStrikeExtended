cmake_minimum_required(VERSION 3.25)
project(CseVolumetricFogTests LANGUAGES CXX)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
find_package(Threads REQUIRED)
enable_testing()

add_library(volumetric_fog_bake STATIC
    "${CSE_ROOT}/src/engine/volumetric_fog_bake.cpp" "${CSE_ROOT}/src/public/cse_fog.cpp")
target_include_directories(volumetric_fog_bake PUBLIC "${CSE_ROOT}/src/engine" "${CSE_ROOT}/src/public")
add_library(volumetric_fog_reference STATIC fog_reference.cpp test_map.cpp)
target_include_directories(volumetric_fog_reference PUBLIC
    "${CMAKE_CURRENT_LIST_DIR}" "${CMAKE_CURRENT_LIST_DIR}/../soft_smoke")
target_link_libraries(volumetric_fog_reference PUBLIC volumetric_fog_bake)
add_executable(volumetric_fog_map_tests map_tests.cpp)
add_executable(volumetric_fog_picture_tests picture_tests.cpp)

foreach(target volumetric_fog_bake volumetric_fog_reference volumetric_fog_map_tests volumetric_fog_picture_tests)
    target_compile_features(${target} PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /EHsc)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        # Without fused operations, as in the engine.
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
    endif()
endforeach()
target_link_libraries(volumetric_fog_bake PUBLIC Threads::Threads)
foreach(target volumetric_fog_map_tests volumetric_fog_picture_tests)
    target_link_libraries(${target} PRIVATE volumetric_fog_reference)
endforeach()

foreach(case angles light which-sun warmth static-brushes open-cubes walls smoothing cube-sizes no-sun threads cancel
        costly broken)
    add_test(NAME volumetric-fog-${case} COMMAND volumetric_fog_map_tests ${case})
endforeach()
foreach(case matched-light free-light sky view-grid matched-limits free-share visible-share)
    add_test(NAME volumetric-fog-${case} COMMAND volumetric_fog_picture_tests ${case})
endforeach()

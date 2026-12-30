cmake_minimum_required(VERSION 3.25)
project(CseAmbientOcclusionTests LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_SRC "${CSE_ROOT}/src")
enable_testing()

# The production function, unchanged.
set(extract "${CSE_ROOT}/tests/fuzz/maps/extract_functions.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}" "${CSE_SRC}/engine/view.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/gamma.inc"
    "${CSE_SRC}/engine/view.cpp" BuildGammaTable COMMAND_ERROR_IS_FATAL ANY)

include(occlusion_directions.cmake)
cse_extract_occlusion_directions("${CMAKE_CURRENT_BINARY_DIR}/shaders")
add_library(occlusion_reference STATIC occlusion_reference.cpp scene.cpp)
target_include_directories(occlusion_reference PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/shaders")
target_include_directories(occlusion_reference PUBLIC "${CMAKE_CURRENT_LIST_DIR}"
    "${CMAKE_CURRENT_LIST_DIR}/../soft_smoke")
# The fog of the reference of ../volumetric_fog.
add_executable(occlusion_formula_tests formula_tests.cpp
    "${CMAKE_CURRENT_LIST_DIR}/../volumetric_fog/fog_reference.cpp")
target_include_directories(occlusion_formula_tests PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../volumetric_fog"
    "${CSE_SRC}/engine" "${CSE_SRC}/public")
add_executable(occlusion_fairness_tests fairness_tests.cpp gamma.cpp rooms.cpp)
target_include_directories(occlusion_fairness_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${CSE_SRC}/engine"
    "${CSE_SRC}/public")

foreach(target occlusion_reference occlusion_formula_tests occlusion_fairness_tests)
    target_compile_features(${target} PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /EHsc /fp:precise)
        target_compile_definitions(${target} PRIVATE _CRT_SECURE_NO_WARNINGS)
    else()
        # Without fused operations, as in the engine.
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
    endif()
endforeach()
foreach(target occlusion_formula_tests occlusion_fairness_tests)
    target_link_libraries(${target} PRIVATE occlusion_reference Threads::Threads)
endforeach()

foreach(case pattern directions steps flat-wall edge-of-two-walls corner railing thin-posts limits fog noise)
    add_test(NAME ambient-occlusion-${case} COMMAND occlusion_formula_tests ${case})
endforeach()
foreach(case standing standing-in-corner crouching-in-corner zoomed brightest mistakes night-vision)
    add_test(NAME ambient-occlusion-fairness-${case} COMMAND occlusion_fairness_tests ${case})
endforeach()

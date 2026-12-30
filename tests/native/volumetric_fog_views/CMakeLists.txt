cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0091 NEW)
project(CseVolumetricFogViews LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_SRC "${CSE_ROOT}/src")
set(features "${CSE_ROOT}/tests/native/cse_features")

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS extract.py ../client_messages/extract.py
    "${CSE_SRC}/engine/mathlib.cpp" "${CSE_SRC}/engine/r_triangle.cpp" "${CSE_SRC}/engine/gl_warp.cpp"
    "${CSE_SRC}/engine/gl_rmain.cpp" "${CSE_SRC}/engine/r_studio.cpp" "${CSE_SRC}/cstrike/cl_dll/tri.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${CMAKE_CURRENT_LIST_DIR}/extract.py"
    "${CSE_SRC}/engine" "${CMAKE_CURRENT_BINARY_DIR}" COMMAND_ERROR_IS_FATAL ANY)

function(views_policy target)
    target_compile_features(${target} PRIVATE cxx_std_17)
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /EHsc /fp:precise /UNDEBUG)
        target_compile_definitions(${target} PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -UNDEBUG -ffp-contract=off)
        target_compile_definitions(${target} PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
    endif()
endfunction()

# Only the production reader of the entities. The tests decide themselves when the light of a map is ready, so a
# stand-in with the same declaration takes the place of the class.
add_library(fog_views_map OBJECT "${CSE_SRC}/engine/volumetric_fog_bake.cpp")
target_include_directories(fog_views_map PRIVATE "${CSE_SRC}/public")
target_compile_definitions(fog_views_map PRIVATE FogBake=ProductionFogBake)
views_policy(fog_views_map)

add_executable(volumetric_fog_views_tests views_tests.cpp engine_side.cpp client_side.cpp world.cpp
    "${CSE_ROOT}/tests/native/volumetric_fog/test_map.cpp" "${features}/info_strings.cpp"
    "${CSE_SRC}/engine/volumetric_fog.cpp" "${CSE_SRC}/engine/cse_feature_drawing.cpp"
    "${CSE_SRC}/engine/cse_client_features.cpp" "${CSE_SRC}/engine/info.cpp"
    "${CSE_SRC}/engine/render/native/render_thread.cpp" "${CSE_SRC}/public/cse_features.cpp"
    "${CSE_SRC}/public/cse_feature_table.cpp" "${CSE_SRC}/public/cse_fog.cpp" "${CSE_SRC}/public/interface.cpp"
    $<TARGET_OBJECTS:fog_views_map>)
target_include_directories(volumetric_fog_views_tests PRIVATE "${CMAKE_CURRENT_BINARY_DIR}"
    "${CSE_ROOT}/tests/native/volumetric_fog" "${CSE_ROOT}/tests/native/soft_smoke" "${CSE_SRC}/public")
target_include_directories(volumetric_fog_views_tests SYSTEM PRIVATE "${CSE_SRC}/engine" "${CSE_SRC}/common"
    "${CSE_SRC}/pm_shared" "${CSE_SRC}/cl_dll" "${CSE_SRC}/utils/vgui/include" "${CSE_SRC}/external/SDL3/include")
target_compile_definitions(volumetric_fog_views_tests PRIVATE CSE_ENABLE_GPU_RENDERER=1 HL25_HW_ENGINE)
views_policy(volumetric_fog_views_tests)
target_link_libraries(volumetric_fog_views_tests PRIVATE Threads::Threads ${CMAKE_DL_LIBS})
if(NOT MSVC)
    target_compile_options(volumetric_fog_views_tests PRIVATE -include "${CSE_SRC}/public/cse_posix_crt.h")
endif()
if(APPLE)
    # The render thread empties an autorelease pool.
    target_link_libraries(volumetric_fog_views_tests PRIVATE objc)
endif()

enable_testing()
foreach(case geometry copy cubes first-view waiting water fog-switch additive without-fog view-kinds two-views values
        bake-failure prepare-failure fill-failure map-change next-server renderer-restart quit viewers quality
        empty-view)
    add_test(NAME volumetric-fog-views-${case} COMMAND volumetric_fog_views_tests ${case})
endforeach()

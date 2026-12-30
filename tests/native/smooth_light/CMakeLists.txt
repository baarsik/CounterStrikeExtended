cmake_minimum_required(VERSION 3.25)
cmake_policy(SET CMP0091 NEW)
project(CseSmoothLightTests LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
find_package(Threads REQUIRED)
get_filename_component(CSE_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(CSE_SRC "${CSE_ROOT}/src")
enable_testing()

# The production functions, unchanged.
set(extract "${CSE_ROOT}/tests/fuzz/maps/extract_functions.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}" "${CSE_SRC}/engine/view.cpp"
    "${CSE_SRC}/engine/gl_rsurf.cpp" "${CSE_SRC}/engine/gl_rlight.cpp" "${CSE_SRC}/engine/gl_rmain.cpp")
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/gamma.inc"
    "${CSE_SRC}/engine/view.cpp" BuildGammaTable COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/lightmap.inc"
    "${CSE_SRC}/engine/gl_rsurf.cpp" "line:^#define MAX_BLOCK_LIGHTS" "line:^colorVec blocklights" LightTableValue
    LightmapColor R_AddDynamicLights R_BuildLightMap COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/view_gamma.inc"
    "${CSE_SRC}/engine/view.cpp" BuildGammaTable V_CheckGamma COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/view_lights.inc"
    "${CSE_SRC}/engine/gl_rlight.cpp" R_MarkLights R_PushDlights COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/view_surfaces.inc"
    "${CSE_SRC}/engine/gl_rsurf.cpp" "line:^#define (MAX_BLOCK_LIGHTS|BACKFACE_EPSILON|TEXTURE_MASK_)"
    "line:^colorVec blocklights" LightTableValue LightmapColor R_AddDynamicLights R_BuildLightMap AllocBlock
    GL_CreateSurfaceLightmap BuildSurfaceDisplayList GL_BuildLightmaps R_ReUploadLightmap R_LightHasChanged
    R_RenderDynamicLightmaps R_UploadLightmap R_DrawSequentialPoly R_RecursiveWorldNode R_SetRenderMode R_DrawWorld R_DrawBrushModel
    COMMAND_ERROR_IS_FATAL ANY)
execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/view_picture.inc"
    "${CSE_SRC}/engine/gl_rmain.cpp" R_ForceCVars R_RenderView COMMAND_ERROR_IS_FATAL ANY)

add_library(engine_light STATIC engine_light.cpp)
target_include_directories(engine_light PUBLIC "${CMAKE_CURRENT_LIST_DIR}")
target_include_directories(engine_light PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
set(engine_headers "${CSE_SRC}/engine" "${CSE_SRC}/common" "${CSE_SRC}/cl_dll" "${CSE_SRC}/public"
    "${CSE_SRC}/pm_shared" "${CSE_SRC}/external/SDL3/include" "${CSE_SRC}/external" "${CSE_SRC}/utils/vgui/include")
target_include_directories(engine_light SYSTEM PRIVATE ${engine_headers})
target_compile_definitions(engine_light PRIVATE HL25_HW_ENGINE)
add_library(smooth_light_page STATIC "${CSE_SRC}/engine/smooth_light_page.cpp" reference.cpp)
target_include_directories(smooth_light_page PUBLIC "${CMAKE_CURRENT_LIST_DIR}" "${CSE_SRC}/engine")
add_executable(engine_light_tests engine_light_tests.cpp)
add_executable(smooth_light_page_tests page_tests.cpp)
# The setting and its pages, with the engine functions that light and draw a map.
add_library(engine_view STATIC engine_view.cpp map_light.cpp "${CSE_SRC}/engine/mathlib.cpp"
    "${CSE_SRC}/engine/smooth_light.cpp" "${CSE_SRC}/engine/smooth_light_border.cpp"
    "${CSE_SRC}/engine/render/native/render_thread.cpp")
# Counts how often the engine looks for the surfaces beside each other.
set_source_files_properties("${CSE_SRC}/engine/smooth_light.cpp" PROPERTIES
    COMPILE_DEFINITIONS FindBorders=CountedFindBorders)
if(APPLE)
    # The render thread empties an autorelease pool.
    target_link_libraries(engine_view PRIVATE objc)
endif()
target_include_directories(engine_view PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_include_directories(engine_view SYSTEM PRIVATE ${engine_headers})
target_compile_definitions(engine_view PRIVATE HL25_HW_ENGINE CSE_ENABLE_GPU_RENDERER=1)
add_executable(smooth_light_view_tests view_tests.cpp)
add_executable(smooth_light_seam_tests seam_tests.cpp)
add_executable(smooth_light_place_tests place_tests.cpp)
# The stock maps.
add_library(map_pages STATIC map_pages.cpp)
add_executable(smooth_light_map_report map_report.cpp)
add_executable(smooth_light_seam_report seam_report.cpp)

foreach(target engine_light engine_view smooth_light_page map_pages engine_light_tests smooth_light_page_tests
        smooth_light_map_report smooth_light_place_tests smooth_light_seam_report smooth_light_seam_tests
        smooth_light_view_tests)
    target_compile_features(${target} PRIVATE cxx_std_17)
    target_include_directories(${target} PRIVATE "${CMAKE_CURRENT_LIST_DIR}/../soft_smoke")
    if(MSVC)
        target_compile_options(${target} PRIVATE /W4 /WX /EHsc /fp:precise)
        target_compile_definitions(${target} PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    else()
        # Without fused operations, as in the engine.
        target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -ffp-contract=off)
        target_compile_definitions(${target} PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
    endif()
endforeach()
if(MSVC)
    # Engine functions as they are, and Windows names in their headers.
    target_compile_options(engine_light PRIVATE /w)
    target_compile_options(engine_view PRIVATE /w)
else()
    target_compile_options(engine_light PRIVATE -w -include "${CSE_SRC}/public/cse_posix_crt.h")
    target_compile_options(engine_view PRIVATE -w -include "${CSE_SRC}/public/cse_posix_crt.h")
endif()
foreach(target engine_light_tests smooth_light_page_tests)
    target_link_libraries(${target} PRIVATE engine_light smooth_light_page Threads::Threads)
endforeach()
foreach(target smooth_light_seam_tests smooth_light_view_tests)
    target_link_libraries(${target} PRIVATE engine_view smooth_light_page Threads::Threads)
endforeach()
target_link_libraries(map_pages PUBLIC engine_view smooth_light_page)
foreach(target smooth_light_map_report smooth_light_place_tests smooth_light_seam_report)
    target_link_libraries(${target} PRIVATE map_pages Threads::Threads)
endforeach()

foreach(case gamma-tables light-bytes light-sources whole-light)
    add_test(NAME smooth-light-today-${case} COMMAND engine_light_tests ${case})
endforeach()
foreach(case writer neighbors shared-edge even-light edges other-surfaces smooth-curve)
    add_test(NAME smooth-light-page-${case} COMMAND smooth_light_page_tests ${case})
endforeach()
foreach(case setting-off marks new-pages switching switching-while-lit preparation failure gamma map-change
        moving-light flicker several-views fewest-uploads changes-unseen fewest-searches early-update)
    add_test(NAME smooth-light-view-${case} COMMAND smooth_light_view_tests ${case})
endforeach()
foreach(case shadow other-surfaces other-light moving-light light-styles setting-off crowded-map
        many-styles many-surfaces many-edges skewed-texture)
    add_test(NAME smooth-light-seam-${case} COMMAND smooth_light_seam_tests ${case})
endforeach()
foreach(case any-size largest-sizes too-many-surfaces)
    add_test(NAME smooth-light-place-${case} COMMAND smooth_light_place_tests ${case})
endforeach()
# These need the maps of an installed Counter-Strike.
add_test(NAME smooth-light-maps COMMAND smooth_light_map_report)
add_test(NAME smooth-light-map-seams COMMAND smooth_light_seam_report)
add_test(NAME smooth-light-map-places COMMAND smooth_light_place_tests stock-maps)
set_tests_properties(smooth-light-maps smooth-light-map-seams smooth-light-map-places PROPERTIES SKIP_RETURN_CODE 77)

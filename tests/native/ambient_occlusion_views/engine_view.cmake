# The part of the engine that draws a view, in the production order, over a small map: engine_view.cpp with the
# production functions that it includes. The project gives it a backend.
find_package(Python3 REQUIRED COMPONENTS Interpreter)
get_filename_component(occlusion_views_root "${CMAKE_CURRENT_LIST_DIR}/../../.." ABSOLUTE)
set(occlusion_views_directory "${CMAKE_CURRENT_LIST_DIR}")

function(cse_add_occlusion_engine_view target)
    set(engine "${occlusion_views_root}/src/engine")
    set(extract "${occlusion_views_root}/tests/fuzz/maps/extract_functions.py")
    set(output "${CMAKE_CURRENT_BINARY_DIR}/${target}")
    file(MAKE_DIRECTORY "${output}")
    # The order of the definitions follows the calls.
    set(warp_functions MakeSkyVec R_ClearSkyBox DrawSkyPolygon ClipSkyPolygon R_DrawSkyBox R_DrawSkyChain
        WaterSinIndex WaterVertex D_SetFadeColor EmitWireFrameWaterPolys EmitWaterPolys)
    set(draw_functions GL_SelectTexture GL_Bind)
    set(surface_functions GL_DisableMultitexture GL_EnableMultitexture R_DrawWaterChain DrawTextureChains
        DrawGLPoly R_SetRenderMode R_DrawSequentialPoly R_RecursiveWorldNode R_DrawWorld
        R_DrawSkyAndWater R_DrawBrushModel)
    set(triangle_functions R_RenderFinalFog)
    set(main_functions R_PlaceEntity R_RotateForEntity R_IsSolidBrushEntity R_DrawOtherEntity R_DrawSpriteEntities
        R_DrawEntitiesOnList R_DrawSolidBrushEntities R_DrawOtherEntities R_DrawSkyAndWaterAfterBrushes
        R_DrawBrushesAndFindWater R_DrawsSolidWorldFirst R_DrawRestAfterSolidWorld
        "line:^constexpr double kNearPlane" R_AdjustHorizontalFov R_VerticalFov R_ServerFarPlane
        "line:^static bool isMainView" R_SetMainView R_IsMainView R_ViewRectangle R_ViewSpread R_Clear R_SetupGL
        R_SetupFrame R_RenderScene R_RenderView)
    foreach(part "gl_warp;warp" "gl_draw;draw" "gl_rsurf;surface" "r_triangle;triangle" "gl_rmain;main")
        list(GET part 0 source)
        list(GET part 1 group)
        set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${engine}/${source}.cpp")
        execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${output}/${source}.inc"
            "${engine}/${source}.cpp" ${${group}_functions} COMMAND_ERROR_IS_FATAL ANY)
    endforeach()
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${output}/r_triangle_sprite.inc"
        "${engine}/r_triangle.cpp" R_TriangleSpriteTexture COMMAND_ERROR_IS_FATAL ANY)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}")

    add_library(${target} STATIC "${occlusion_views_directory}/engine_view.cpp"
        "${occlusion_views_directory}/graphics_slots.cpp" "${engine}/ambient_occlusion.cpp" "${engine}/bloom.cpp"
        "${engine}/bloom_map.cpp" "${engine}/bloom_view.cpp" "${engine}/bloom_world.cpp" "${engine}/effect_view.cpp"
        "${engine}/mathlib.cpp" "${engine}/world_effect.cpp")
    # The tests choose the strength of the shade in the place where the view is described.
    set_source_files_properties("${engine}/ambient_occlusion.cpp" PROPERTIES
        COMPILE_DEFINITIONS DescribeWorldView=DescribeTestView)
    target_compile_features(${target} PUBLIC cxx_std_17)
    target_include_directories(${target} PUBLIC "${occlusion_views_directory}")
    target_include_directories(${target} PRIVATE "${output}")
    set(source_directory "${occlusion_views_root}/src")
    target_include_directories(${target} SYSTEM PRIVATE "${engine}" "${engine}/render" "${source_directory}/common"
        "${source_directory}/cl_dll" "${source_directory}/public" "${source_directory}/pm_shared"
        "${source_directory}/external/SDL3/include" "${source_directory}/external"
        "${source_directory}/utils/vgui/include")
    target_compile_definitions(${target} PRIVATE HL25_HW_ENGINE CSE_ENABLE_GPU_RENDERER=1)
    # Engine functions as they are, and Windows names in their headers.
    if(MSVC)
        target_compile_options(${target} PRIVATE /w /EHsc /fp:precise)
        target_compile_definitions(${target} PRIVATE WIN32 NOMINMAX _CRT_SECURE_NO_WARNINGS)
    else()
        target_compile_options(${target} PRIVATE -w -ffp-contract=off
            -include "${source_directory}/public/cse_posix_crt.h")
        target_compile_definitions(${target} PRIVATE POSIX $<$<PLATFORM_ID:Darwin>:OSX>)
    endif()
endfunction()

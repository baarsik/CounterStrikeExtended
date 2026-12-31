cmake_minimum_required(VERSION 3.25)
include("${CMAKE_CURRENT_LIST_DIR}/../Fuzz.cmake")
project(CseFuzzMaps LANGUAGES CXX)
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(engine "${CSE_ROOT}/src/engine")
set(extract "${CMAKE_CURRENT_LIST_DIR}/extract_functions.py")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${extract}")

function(extract_functions output source)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${engine}/${source}")
    execute_process(COMMAND "${Python3_EXECUTABLE}" "${extract}" "${CMAKE_CURRENT_BINARY_DIR}/${output}"
        "${engine}/${source}" ${ARGN} COMMAND_ERROR_IS_FATAL ANY)
endfunction()

set(loader Mod_FindName Mod_GetVisibilityInfo RadiusFromBounds Mod_PointInLeaf
    Mod_LoadEntities Mod_LoadVertexes Mod_LoadEdges Mod_LoadSurfedges Mod_LoadLighting Mod_LoadVisibility
    Mod_LoadPlanes Mod_LoadTexinfo CalcSurfaceExtents Mod_LoadFaces Mod_LoadMarksurfaces Mod_LoadLeafs Mod_SetParent
    Mod_LoadNodes Mod_LoadClipnodes Mod_LoadSubmodels Mod_MakeHull0 Mod_LoadTextures Mod_OwnsInlineModels
    Mod_LoadBrushModel)
extract_functions(client_loader.inc gl_model.cpp Mod_LumpCount ${loader})
extract_functions(server_loader.inc model.cpp Mod_FillInCRCInfo ${loader})
extract_functions(strings.inc common.cpp
    "line:^static constexpr .* (STRING_NOT_EQUAL|CASE_INSENSITIVE_COMPARE_LIMIT|MEMORY_WORD_[A-Z_]+) ="
    "line:^(char com_token|qboolean com_ignorecolons|static qboolean s_com_token_unget)"
    Q_CompareIgnoreCase Q_memset Q_memcpy Q_strcpy Q_strncpy Q_strcat Q_strlen Q_strcmp Q_strncmp Q_strcasecmp
    Q_strncasecmp Q_strnicmp Q_stricmp Q_strstr COM_FileBase_s COM_Parse)
extract_functions(server_hulls.inc world.cpp SV_FindTouchedLeafs SV_HullPointContents SV_RecursiveHullCheck)
extract_functions(server_visibility.inc sv_main.cpp SV_ModelLeafIndex SV_PointLeafnum SV_AddToFatPVS SV_FatPVS
    SV_AddToFatPAS SV_FatPAS SV_CheckVisibility)
extract_functions(player_hulls.inc pmovetst.cpp PM_HullPointContents PM_RecursiveHullCheck)
extract_functions(surface_at_point.inc pr_cmds.cpp SurfaceAtPoint)
extract_functions(lights.inc gl_rlight.cpp R_MarkLights RecursiveLightPoint)
extract_functions(water.inc gl_warp.cpp "line:^#define SUBDIVIDE_SIZE" BoundPoly SubdividePolygon GL_SubdivideSurface)
extract_functions(surfaces.inc gl_rsurf.cpp "line:^#define MAX_BLOCK_LIGHTS"
    "line:^colorVec blocklights" R_MarkLeaves R_RecursiveWorldNode
    R_TextureAnimation LightTableValue LightmapColor R_AddDynamicLights R_BuildLightMap AllocBlock GL_CreateSurfaceLightmap
    BuildSurfaceDisplayList GL_BuildLightmaps)

# The client and the dedicated server each have their own loader and their own layout of a loaded map.
foreach(program IN ITEMS client server)
    set(name maps_${program}_fuzzer)
    cse_add_fuzzer(${name} 80000 maps_fuzzer.cpp "${engine}/cmodel.cpp" "${engine}/mathlib.cpp"
        "${engine}/textures.cpp" "${engine}/unicode_strtools.cpp")
    target_include_directories(${name} PRIVATE "${CMAKE_CURRENT_BINARY_DIR}" "${engine}" "${CSE_ROOT}/src/common"
        "${CSE_ROOT}/src/cl_dll" "${CSE_ROOT}/src/public" "${CSE_ROOT}/src/pm_shared"
        "${CSE_ROOT}/src/external/SDL3/include" "${CSE_ROOT}/src/external" "${CSE_ROOT}/src/utils/vgui/include")
    if(MSVC)
        target_compile_options(${name} PRIVATE /w)
    else()
        # A light or a coordinate too large for an integer becomes some other number, and at worst a face has the wrong
        # light. The memory checks see it when the game uses such a number as an index.
        target_compile_options(${name} PRIVATE -include "${CSE_ROOT}/src/public/cse_posix_crt.h" -w
            -fno-sanitize=float-cast-overflow,signed-integer-overflow)
    endif()
endforeach()
target_sources(maps_client_fuzzer PRIVATE "${engine}/smooth_light_border.cpp" "${engine}/bloom_map.cpp"
    "${engine}/bloom_world.cpp")
target_compile_definitions(maps_client_fuzzer PRIVATE HL25_HW_ENGINE)
target_compile_definitions(maps_server_fuzzer PRIVATE CSE_DEDICATED_ENGINE)

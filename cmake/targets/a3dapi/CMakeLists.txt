# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(a3dapi SHARED "a3dapi")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(a3dapi PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/D_MBCS>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  set_property(TARGET a3dapi PROPERTY CXX_STANDARD 17)
  target_compile_definitions(a3dapi PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    WIN32
    _WINDOWS
    _USRDLL
    WIN32_LEAN_AND_MEAN
    NOMINMAX)
  target_include_directories(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi")
  set_property(TARGET a3dapi APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_link_options(a3dapi PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:ICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    /IGNORE:4222
    /INCREMENTAL:NO
    /MANIFEST:NO)
  cse_game_module_exports(a3dapi "${CSE_SDK_DIR}/a3dapi/a3dapi.def" "${CSE_ROOT}/cmake/exports/a3dapi.def")
  target_link_libraries(a3dapi PRIVATE version.lib winmm.lib user32.lib ole32.lib uuid.lib dxguid.lib)
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/A3d3.cpp"
    "${CSE_SDK_DIR}/a3dapi/a3d_guids.cpp"
    "${CSE_SDK_DIR}/a3dapi/resman.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_objects.cpp"
    APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Debug>:/Od>" "$<$<CONFIG:Release>:/O2>")
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/dal_a2d.cpp"
    "${CSE_SDK_DIR}/a3dapi/dalinfo.cpp"
    APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Debug>:/Od>" "$<$<CONFIG:Release>:/O2>" /EHsc)
  set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/A3dGeom.cpp" APPEND PROPERTY COMPILE_OPTIONS
    "$<$<CONFIG:Debug>:/Od>"
    "$<$<CONFIG:Release>:/O2>"
    /fp:precise)
  set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/A3dGeom.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    A3D_GEOMETRY_CORE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    WIN32
    _WINDOWS
    _USRDLL
    WIN32_LEAN_AND_MEAN
    NOMINMAX)
  set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/A3dScene.cpp" APPEND PROPERTY COMPILE_OPTIONS
    "$<$<CONFIG:Debug>:/Od>"
    "$<$<CONFIG:Release>:/O2>"
    /EHsc
    /fp:precise)
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/apimapper.cpp"
    "${CSE_SDK_DIR}/a3dapi/A3dSource.cpp"
    "${CSE_SDK_DIR}/a3dapi/matrix_inverse.cpp"
    APPEND PROPERTY COMPILE_OPTIONS "$<$<CONFIG:Debug>:/Od>" "$<$<CONFIG:Release>:/O2>" /fp:strict)
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/a2d.cpp"
    "${CSE_SDK_DIR}/a3dapi/source_reflections.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_finalize.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /O2 /fp:precise /Oi)
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/a2dbuffer.cpp"
    "${CSE_SDK_DIR}/a3dapi/source_geometry.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /O2 /fp:precise)
  set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/spatial_audio.cpp" APPEND PROPERTY COMPILE_OPTIONS /O2 /fp:strict /Oi)
  set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/rotation.cpp" APPEND PROPERTY COMPILE_OPTIONS /O2 /EHsc /fp:fast /Oi)
  set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_acoustics.cpp" APPEND PROPERTY COMPILE_OPTIONS
    /O2
    /fp:strict)
  set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_submission.cpp" APPEND PROPERTY COMPILE_OPTIONS
    /O2
    /EHa
    /fp:precise
    /Oi)
  set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_state.cpp" APPEND PROPERTY COMPILE_OPTIONS /O2 /Oi)
else()
  target_compile_features(a3dapi PRIVATE cxx_std_17)
  target_compile_options(a3dapi PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(a3dapi PRIVATE OSX POSIX)
    target_link_options(a3dapi PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(a3dapi PRIVATE
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:-O0>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:-O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Wall>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Wextra>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Werror=shorten-64-to-32>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Werror=pointer-to-int-cast>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-ffp-model=precise>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-ffp-contract=off>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:${CSE_CLANG_NONFATAL_WARNINGS}>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Wno-overriding-option>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Werror>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:-g>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:-g>"
    "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>"
    "$<$<COMPILE_LANGUAGE:CXX>:-frtti>"
    "$<$<COMPILE_LANGUAGE:CXX>:-funwind-tables>")
  target_compile_definitions(a3dapi PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    _USRDLL
    WIN32_LEAN_AND_MEAN
    NOMINMAX)
  target_include_directories(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi")
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/dal_a2d.cpp"
    "${CSE_SDK_DIR}/a3dapi/dalinfo.cpp"
    "${CSE_SDK_DIR}/a3dapi/A3dScene.cpp"
    APPEND PROPERTY COMPILE_OPTIONS
      "$<$<CONFIG:Debug>:-O0>"
      "$<$<CONFIG:Release>:-O2>"
      -Wall
      -Wextra
      -Werror=shorten-64-to-32
      -Werror=pointer-to-int-cast
      -ffp-model=precise
      -ffp-contract=off
      ${CSE_CLANG_NONFATAL_WARNINGS}
      -Wno-overriding-option
      -Werror
      -fexceptions
      -frtti
      -funwind-tables)
  set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/A3dGeom.cpp" APPEND PROPERTY COMPILE_OPTIONS
    "$<$<CONFIG:Debug>:-O0>"
    "$<$<CONFIG:Release>:-O2>"
    -Wall
    -Wextra
    -Werror=shorten-64-to-32
    -Werror=pointer-to-int-cast
    -ffp-model=precise
    -ffp-contract=off
    ${CSE_CLANG_NONFATAL_WARNINGS}
    -Wno-overriding-option
    -Werror
    -fno-exceptions
    -frtti
    -funwind-tables)
  set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/A3dGeom.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    A3D_GEOMETRY_CORE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    _USRDLL
    WIN32_LEAN_AND_MEAN
    NOMINMAX)
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/apimapper.cpp"
    "${CSE_SDK_DIR}/a3dapi/A3dSource.cpp"
    "${CSE_SDK_DIR}/a3dapi/matrix_inverse.cpp"
    APPEND PROPERTY COMPILE_OPTIONS
      "$<$<CONFIG:Debug>:-O0>"
      "$<$<CONFIG:Release>:-O2>"
      -Wall
      -Wextra
      -Werror=shorten-64-to-32
      -Werror=pointer-to-int-cast
      -ffp-model=strict
      -ffp-contract=off
      ${CSE_CLANG_NONFATAL_WARNINGS}
      -Werror
      -fno-exceptions
      -frtti
      -funwind-tables)
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/a2d.cpp"
    "${CSE_SDK_DIR}/a3dapi/source_reflections.cpp"
    "${CSE_SDK_DIR}/a3dapi/a2dbuffer.cpp"
    "${CSE_SDK_DIR}/a3dapi/source_geometry.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_finalize.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_state.cpp"
    APPEND PROPERTY COMPILE_OPTIONS
      -O2
      -Wall
      -Wextra
      -Werror=shorten-64-to-32
      -Werror=pointer-to-int-cast
      -ffp-model=precise
      -ffp-contract=off
      ${CSE_CLANG_NONFATAL_WARNINGS}
      -Wno-overriding-option
      -Werror
      -fno-exceptions
      -frtti
      -funwind-tables)
  set_property(SOURCE
    "${CSE_SDK_DIR}/a3dapi/spatial_audio.cpp"
    "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_acoustics.cpp"
    APPEND PROPERTY COMPILE_OPTIONS
      -O2
      -Wall
      -Wextra
      -Werror=shorten-64-to-32
      -Werror=pointer-to-int-cast
      -ffp-model=strict
      -ffp-contract=off
      ${CSE_CLANG_NONFATAL_WARNINGS}
      -Werror
      -fno-exceptions
      -frtti
      -funwind-tables)
  set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/rotation.cpp" APPEND PROPERTY COMPILE_OPTIONS
    -O2
    -Wall
    -Wextra
    -Werror=shorten-64-to-32
    -Werror=pointer-to-int-cast
    -ffast-math
    ${CSE_CLANG_NONFATAL_WARNINGS}
    -Werror
    -fexceptions
    -frtti
    -funwind-tables)
  set_property(SOURCE "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_submission.cpp" APPEND PROPERTY COMPILE_OPTIONS
    -O2
    -Wall
    -Wextra
    -Werror=shorten-64-to-32
    -Werror=pointer-to-int-cast
    -ffp-model=precise
    -ffp-contract=off
    ${CSE_CLANG_NONFATAL_WARNINGS}
    -Wno-overriding-option
    -Werror
    -fexceptions
    -frtti
    -funwind-tables)
endif()
cse_runtime_directory(a3dapi "")
if(NOT WIN32)
  cse_link_sdl3(a3dapi Debug)
  cse_link_sdl3(a3dapi Release)
endif()

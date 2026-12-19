# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../ClangNonfatalWarnings.cmake")
cse_a3d_geometry_source("geometry_objects.cpp" "A3D_GEOMETRY_OBJECTS")
cse_a3d_geometry_source("geometry_finalize.cpp" "A3D_GEOMETRY_FINALIZE")
cse_a3d_geometry_source("geometry_acoustics.cpp" "A3D_GEOMETRY_ACOUSTICS")
cse_a3d_geometry_source("geometry_submission.cpp" "A3D_GEOMETRY_SUBMISSION")
cse_a3d_geometry_source("geometry_state.cpp" "A3D_GEOMETRY_STATE")
target_sources(a3dapi PRIVATE
  "${CSE_SDK_DIR}/a3dapi/A3d3.cpp"
  "${CSE_SDK_DIR}/a3dapi/a3d_guids.cpp"
  "${CSE_SDK_DIR}/a3dapi/resman.cpp"
  "${CSE_SDK_DIR}/a3dapi/dal_a2d.cpp"
  "${CSE_SDK_DIR}/a3dapi/dalinfo.cpp"
  "${CSE_SDK_DIR}/a3dapi/A3dGeom.cpp"
  "${CSE_SDK_DIR}/a3dapi/A3dScene.cpp"
  "${CSE_SDK_DIR}/a3dapi/apimapper.cpp"
  "${CSE_SDK_DIR}/a3dapi/A3dSource.cpp"
  "${CSE_SDK_DIR}/a3dapi/matrix_inverse.cpp"
  "${CSE_SDK_DIR}/a3dapi/a2d.cpp"
  "${CSE_SDK_DIR}/a3dapi/source_reflections.cpp"
  "${CSE_SDK_DIR}/a3dapi/a2dbuffer.cpp"
  "${CSE_SDK_DIR}/a3dapi/source_geometry.cpp"
  "${CSE_SDK_DIR}/a3dapi/spatial_audio.cpp"
  "${CSE_SDK_DIR}/a3dapi/rotation.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_objects.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_finalize.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_acoustics.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_submission.cpp"
  "${CMAKE_CURRENT_BINARY_DIR}/generated/geometry_state.cpp"
)
if(WIN32)
  target_sources(a3dapi PRIVATE
    "${CSE_SDK_DIR}/a3dapi/a3dapi.rc"
  )
endif()
if(NOT WIN32)
  target_sources(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi/native_provider.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_provider.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_provider.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  endif()
  target_sources(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi/native_buffer.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_buffer.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_buffer.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  endif()
  target_sources(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi/native_mix.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_mix.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_mix.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  endif()
  target_sources(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi/native_platform.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_platform.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_platform.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  endif()
  target_sources(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi/native_exports.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_exports.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_exports.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  endif()
  target_sources(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi/native_notifications.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_notifications.cpp" APPEND PROPERTY COMPILE_OPTIONS
      /EHs-c-
      /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_notifications.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  endif()
  target_sources(a3dapi PRIVATE "${CSE_SDK_DIR}/a3dapi/native_output.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_output.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/a3dapi/native_output.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  endif()
endif()

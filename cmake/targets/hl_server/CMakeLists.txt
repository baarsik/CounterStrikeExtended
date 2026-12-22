# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(hl_server SHARED "hl")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(hl_server PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W3>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Gy>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Oi>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/GL>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  target_compile_definitions(hl_server PRIVATE
    WIN32
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    _WINDOWS
    QUIVER
    VOXEL
    QUAKE2
    VALVE_DLL
    CLIENT_WEAPONS
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS)
  target_include_directories(hl_server PRIVATE
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/engine")
  set_property(TARGET hl_server APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_link_options(hl_server PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:NOICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /SUBSYSTEM:WINDOWS
    "$<$<CONFIG:Debug>:/INCREMENTAL>")
  cse_game_module_exports(hl_server "${CSE_SDK_DIR}/dlls/hl.def" "${CSE_ROOT}/cmake/exports/hl_server.def")
  target_link_options(hl_server PRIVATE "$<$<CONFIG:Release>:/LTCG>" "$<$<CONFIG:Release>:/INCREMENTAL:NO>")
  set_property(SOURCE "${CSE_SDK_DIR}/dlls/saved_callbacks.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc /std:c++17)
  set_property(SOURCE "${CSE_SDK_DIR}/dlls/node_routes.cpp" "${CSE_SDK_DIR}/dlls/nodes.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  target_compile_features(hl_server PRIVATE cxx_std_17)
  target_compile_options(hl_server PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(hl_server PRIVATE OSX POSIX)
  endif()
  target_compile_options(hl_server PRIVATE "$<$<CONFIG:Release>:-flto>")
  target_link_options(hl_server PRIVATE "$<$<CONFIG:Release>:-flto>")
  if(APPLE)
    target_link_options(hl_server PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(hl_server PRIVATE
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
    "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>"
    "$<$<COMPILE_LANGUAGE:CXX>:-frtti>"
    "$<$<COMPILE_LANGUAGE:CXX>:-funwind-tables>")
  target_compile_definitions(hl_server PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    QUIVER
    VOXEL
    QUAKE2
    VALVE_DLL
    CLIENT_WEAPONS)
  target_include_directories(hl_server PRIVATE
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/engine")
  set_property(SOURCE "${CSE_SDK_DIR}/dlls/saved_callbacks.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
    -fexceptions
    -frtti
    -funwind-tables)
endif()
cse_runtime_directory(hl_server "valve/dlls")

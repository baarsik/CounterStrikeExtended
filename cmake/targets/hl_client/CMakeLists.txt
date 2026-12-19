# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(hl_client SHARED "client")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(hl_client PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W3>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Gy>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Oi>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/GL>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  target_compile_definitions(hl_client PRIVATE
    WIN32
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    _WINDOWS
    CLIENT_DLL
    CLIENT_WEAPONS
    HL_DLL
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS)
  target_include_directories(hl_client PRIVATE
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/utils/vgui/include"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(TARGET hl_client APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_link_options(hl_client PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:ICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /SUBSYSTEM:WINDOWS
    "$<$<CONFIG:Debug>:/INCREMENTAL>")
  cse_game_module_exports(hl_client "${CSE_ROOT}/cmake/exports/win32/hl_cdll.def" "${CSE_ROOT}/cmake/exports/hl_client.def")
  target_link_libraries(hl_client PRIVATE wsock32.lib)
  cse_link_sdl3(hl_client Debug)
  target_link_options(hl_client PRIVATE "$<$<CONFIG:Release>:/LTCG>" "$<$<CONFIG:Release>:/INCREMENTAL:NO>")
  cse_link_sdl3(hl_client Release)
else()
  target_compile_features(hl_client PRIVATE cxx_std_17)
  target_compile_options(hl_client PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(hl_client PRIVATE OSX POSIX)
  endif()
  target_compile_options(hl_client PRIVATE "$<$<CONFIG:Release>:-flto>")
  target_link_options(hl_client PRIVATE "$<$<CONFIG:Release>:-flto>")
  if(APPLE)
    target_link_options(hl_client PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(hl_client PRIVATE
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
  target_compile_definitions(hl_client PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    CLIENT_DLL
    CLIENT_WEAPONS
    HL_DLL)
  target_include_directories(hl_client PRIVATE
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/utils/vgui/include"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}/external/SDL3/include")
  cse_link_sdl3(hl_client Debug)
  cse_link_sdl3(hl_client Release)
endif()
target_link_libraries(hl_client PRIVATE vgui)
cse_runtime_directory(hl_client "valve/cl_dlls")

# Shared image codec uses the same CRT as this module.
cse_link_webp(hl_client)
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  # The command menu parser guards its Windows file parsing with try/catch.
  set_property(SOURCE "${CSE_SDK_DIR}/cl_dll/vgui_TeamFortressViewport.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()

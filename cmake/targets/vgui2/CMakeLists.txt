# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(vgui2 SHARED "vgui2")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(vgui2 PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/EHsc>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/D_MBCS>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  set_property(TARGET vgui2 PROPERTY CXX_STANDARD 14)
  target_compile_definitions(vgui2 PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    WIN32
    _WINDOWS
    _USRDLL
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_DEPRECATE)
  target_include_directories(vgui2 PRIVATE
    "${CSE_SDK_DIR}/vgui2/src"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/vgui2/src/vgui_surfacelib"
    "${CSE_SDK_DIR}/public")
  set_property(TARGET vgui2 APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(vgui2 PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:ICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    /EXPORT:CreateInterface
    "$<$<CONFIG:Debug>:/INCREMENTAL>")
  target_link_libraries(vgui2 PRIVATE shell32.lib shlwapi.lib winmm.lib)
  target_link_options(vgui2 PRIVATE "$<$<CONFIG:Release>:/INCREMENTAL:NO>")
else()
  target_compile_features(vgui2 PRIVATE cxx_std_17)
  target_compile_options(vgui2 PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(vgui2 PRIVATE OSX POSIX)
    target_link_options(vgui2 PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(vgui2 PRIVATE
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
    "$<$<COMPILE_LANGUAGE:CXX>:-fexceptions>"
    "$<$<COMPILE_LANGUAGE:CXX>:-frtti>"
    "$<$<COMPILE_LANGUAGE:CXX>:-funwind-tables>")
  target_compile_definitions(vgui2 PRIVATE "$<$<CONFIG:Debug>:_DEBUG>" _USRDLL _CRT_NONSTDC_NO_DEPRECATE)
  target_include_directories(vgui2 PRIVATE
    "${CSE_SDK_DIR}/vgui2/src"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/vgui2/src/vgui_surfacelib"
    "${CSE_SDK_DIR}/public")
endif()
cse_runtime_directory(vgui2 "")
if(NOT WIN32)
  cse_link_sdl3(vgui2 Debug)
  cse_link_sdl3(vgui2 Release)
endif()

# Shared image codec uses the same CRT as this module.
cse_link_webp(vgui2)
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()

# Keep last: launchers pin this image's signed bytes.
cse_macos_sign_pinned_image(vgui2)

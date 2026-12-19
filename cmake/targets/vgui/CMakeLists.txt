# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(vgui SHARED "vgui")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(vgui PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/EHsc>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  set_property(TARGET vgui PROPERTY CXX_STANDARD 17)
  target_compile_definitions(vgui PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    "$<$<CONFIG:Release>:NDEBUG>"
    WIN32
    _WINDOWS
    _USRDLL
    VGUI_EXPORTS)
  target_include_directories(vgui PRIVATE
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/include"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/common")
  set_property(TARGET vgui APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_link_options(vgui PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    "/EXPORT:VguiEmptyString,@395,DATA,EXPORTAS,??_C@_00A@?$AA@"
    "$<$<CONFIG:Debug>:/INCREMENTAL>"
    "$<$<CONFIG:Release>:/INCREMENTAL:NO>"
    /MANIFEST:NO)
  target_link_libraries(vgui PRIVATE kernel32.lib user32.lib gdi32.lib advapi32.lib)
else()
  target_compile_features(vgui PRIVATE cxx_std_17)
  target_compile_options(vgui PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(vgui PRIVATE OSX POSIX)
  else()
    target_compile_definitions(vgui PRIVATE POSIX)
  endif()
  if(APPLE)
    target_link_options(vgui PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(vgui PRIVATE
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
  target_compile_definitions(vgui PRIVATE "$<$<CONFIG:Debug>:_DEBUG>" "$<$<CONFIG:Release>:NDEBUG>" _USRDLL VGUI_EXPORTS)
  target_include_directories(vgui PRIVATE
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/include"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/common")
endif()
cse_runtime_directory(vgui "")
if(NOT WIN32)
  cse_link_sdl3(vgui Debug)
  cse_link_sdl3(vgui Release)
endif()
if(CSE_TARGET_OS STREQUAL linux)
  # The SDL App backend maps legacy text through the FreeType-backed raster helpers.
  cse_link_linux_fonts(vgui Freetype::Freetype)
endif()

# Shared image codec uses the same CRT as this module.
cse_link_webp(vgui)
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()

# Keep last: launchers pin this image's signed bytes.
cse_macos_sign_pinned_image(vgui)

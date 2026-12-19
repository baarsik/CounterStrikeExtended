# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../ClangNonfatalWarnings.cmake")
target_sources(vgui2 PRIVATE
  "${CSE_SDK_DIR}/common/image_codec.cpp"
  "${CSE_SDK_DIR}/vgui2/src/Bitmap.cpp"
  "${CSE_SDK_DIR}/vgui2/src/Border.cpp"
  "${CSE_SDK_DIR}/vgui2/src/fileimage.cpp"
  "${CSE_SDK_DIR}/vgui2/src/InputWin32.cpp"
  "${CSE_SDK_DIR}/vgui2/src/LocalizedStringTable.cpp"
  "${CSE_SDK_DIR}/vgui2/src/MemoryBitmap.cpp"
  "${CSE_SDK_DIR}/vgui2/src/MessageListener.cpp"
  "${CSE_SDK_DIR}/public/characterset.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/filesystem_helpers.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/interface.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/KeyValues.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/MemPool.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/UnicodeFileHelpers.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/UtlBuffer.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/utllinkedlist_inst.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/utlpriorityqueue_inst.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/utlrbtree.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/utlsymbol.cpp"
  "${CSE_SDK_DIR}/vgui2/src/public/utlvector_inst.cpp"
  "${CSE_SDK_DIR}/vgui2/src/Scheme.cpp"
  "${CSE_SDK_DIR}/vgui2/src/Surface.cpp"
  "${CSE_SDK_DIR}/vgui2/src/System.cpp"
  "${CSE_SDK_DIR}/vgui2/src/vgui.cpp"
  "${CSE_SDK_DIR}/vgui2/src/vgui_internal.cpp"
  "${CSE_SDK_DIR}/vgui2/src/vgui_surfacelib/vgui_key_translation.cpp"
  "${CSE_SDK_DIR}/vgui2/src/VGuiKeyValues.cpp"
  "${CSE_SDK_DIR}/vgui2/src/VPanel.cpp"
  "${CSE_SDK_DIR}/vgui2/src/VPanelWrapper.cpp"
  "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/FontAmalgam.cpp"
  "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/FontManager.cpp"
  "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/linuxfont.cpp"
)
if(APPLE)
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/native/MacFontDiscovery.cpp")
  set_property(SOURCE "${CSE_SDK_DIR}/vgui2/src/Surface.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/vgui2/src/SurfaceSDL.cpp")
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/vgui2/src/native/StandaloneWindow.cpp")
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/vgui2/src/native/StandaloneRaster.cpp")
  set_property(SOURCE "${CSE_SDK_DIR}/vgui2/src/System.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/vgui2/src/SystemMac.cpp")
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/vgui2/src/NativeSystemClock.cpp")
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/vgui2/src/NativeClipboard.cpp")
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/common/mac_settings_store.cpp")
  cse_link_native_font_services(vgui2)
endif()
if(NOT WIN32)
  target_sources(vgui2 PRIVATE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp" APPEND PROPERTY COMPILE_OPTIONS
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

# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../ClangNonfatalWarnings.cmake")
target_sources(hlds PRIVATE
  "${CSE_SDK_DIR}/common/interface_language_preference.cpp"
  "${CSE_SDK_DIR}/dedicated/sys_ded.cpp"
  "${CSE_SDK_DIR}/dedicated/CreateMultiplayerGameServerPage.cpp"
  "${CSE_SDK_DIR}/dedicated/AdminServer.cpp"
  "${CSE_SDK_DIR}/dedicated/console/conproc.cpp"
  "${CSE_SDK_DIR}/common/textconsole.cpp"
  "${CSE_SDK_DIR}/common/TextConsoleWin32.cpp"
  "${CSE_SDK_DIR}/common/commandline.cpp"
  "${CSE_SDK_DIR}/common/netapi.cpp"
  "${CSE_SDK_DIR}/common/ObjectList.cpp"
  "${CSE_SDK_DIR}/engine/interface.cpp"
  "${CSE_SDK_DIR}/engine/mem.c"
  "${CSE_SDK_DIR}/engine/KeyValues.cpp"
  "${CSE_SDK_DIR}/engine/utlbuffer.cpp"
  "${CSE_SDK_DIR}/engine/utlsymbol.cpp"
  "${CSE_SDK_DIR}/engine/MemPool.cpp"
  "${CSE_SDK_DIR}/engine/controls.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/controls.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/AnimatingImagePanel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/BitmapImagePanel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/BuildGroup.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/BuildModeDialog.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Button.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/CheckButton.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ComboBox.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Divider.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/EditablePanel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/FocusNavGroup.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Frame.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/HTML.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Image.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ImageList.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ImagePanel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Label.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ListPanel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Menu.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/MenuButton.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/MenuItem.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/MessageBox.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Panel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/PanelListPanel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ProgressBar.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ProgressBox.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/PropertyPage.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/PropertySheet.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/QueryBox.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/RadioButton.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/RichText.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ScrollBar.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ScrollBarSlider.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/TextEntry.cpp"
  "${CSE_SDK_DIR}/common/TextEntryClipboard.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/TextImage.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ToggleButton.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Tooltip.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/URLLabel.cpp"
)
if(WIN32)
  target_sources(hlds PRIVATE
    "${CSE_SDK_DIR}/dedicated/hlds.rc"
  )
endif()
if(APPLE)
  set_property(SOURCE "${CSE_SDK_DIR}/dedicated/sys_ded.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/dedicated/native/main.cpp")
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/dedicated/native/DedicatedSession.cpp")
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/dedicated/native/DedicatedModuleSet.cpp")
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/dedicated/native/NativeGui.cpp")
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/dedicated/native/AdminFiles.cpp")
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/dedicated/native/Signals.cpp")
  set_property(SOURCE "${CSE_SDK_DIR}/common/TextConsoleWin32.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/dedicated/native/TextConsolePosix.cpp")
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/launcher/native/MacRuntimeSession.cpp")
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/launcher/native/VGui1HostImageOwner.cpp")
elseif(CSE_TARGET_OS STREQUAL linux)
  # Linux runs the text console only and loads its cohort like the Windows host.
  set_property(SOURCE "${CSE_SDK_DIR}/dedicated/sys_ded.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  set_property(SOURCE "${CSE_SDK_DIR}/common/TextConsoleWin32.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  set_property(SOURCE "${CSE_SDK_DIR}/dedicated/AdminServer.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  set_property(SOURCE "${CSE_SDK_DIR}/dedicated/CreateMultiplayerGameServerPage.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hlds PRIVATE
    "${CSE_SDK_DIR}/dedicated/native/main.cpp"
    "${CSE_SDK_DIR}/dedicated/native/DedicatedSession.cpp"
    "${CSE_SDK_DIR}/dedicated/native/DedicatedModuleSetLinux.cpp"
    "${CSE_SDK_DIR}/dedicated/native/NativeGuiUnavailable.cpp"
    "${CSE_SDK_DIR}/dedicated/native/Signals.cpp"
    "${CSE_SDK_DIR}/dedicated/native/TextConsolePosix.cpp"
  )
endif()
if(APPLE AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/launcher/native/SocketImageOwner.cpp")
  cse_require_apple_main_image_publisher(hlds socket-v1)
endif()
if(NOT WIN32)
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp")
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

if(APPLE)
  target_sources(hlds PRIVATE "${CSE_SDK_DIR}/common/mac_settings_store.cpp")
  target_link_libraries(hlds PRIVATE "-framework CoreFoundation")
endif()

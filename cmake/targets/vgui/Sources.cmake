# Authoritative CMake build definition; edit this file directly.
target_sources(vgui PRIVATE
  "${CSE_SDK_DIR}/common/image_codec.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/App.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Bitmap.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/BitmapTGA.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Border.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/BorderLayout.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/BorderPair.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/BuildGroup.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Button.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/ButtonGroup.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/CheckButton.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Color.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/common/fileimage.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/common/vfontdata.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/ConfigWizard.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Cursor.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Dar.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/DataInputStream.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/DefaultCursor.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Desktop.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/DesktopIcon.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/EditPanel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/EtchedBorder.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Exports.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/FileInputStream.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/FlowLayout.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/FocusNavGroup.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Font.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Frame.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/HeaderPanel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Image.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/ImagePanel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/IntLabel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Label.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Layout.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/LineBorder.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/ListPanel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/LoweredBorder.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Menu.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/MenuItem.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/MenuSeparator.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/MessageBox.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/MiniApp.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Panel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/PopupMenu.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/ProgressBar.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/RadioButton.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/RaisedBorder.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Scheme.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/ScrollBar.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/ScrollPanel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Slider.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/StackLayout.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/String.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/Surface.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/SurfaceBase.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/TablePanel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/TabPanel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/TaskBar.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/TextEntry.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/TextGrid.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/TextImage.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/TextPanel.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/ToggleButton.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/TreeFolder.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/vgui.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/App.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/Debug.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/Font.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/Surface.cpp"
  "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/WizardPanel.cpp"
)
if(APPLE)
  cse_define_mac_font_registration_service("${CSE_SDK_DIR}/vgui2/vgui_surfacelib/native/MacFontRegistration.cpp")
  set_property(SOURCE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/App.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/macos/App.cpp")
  set_property(SOURCE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/Surface.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/macos/Surface.cpp")
  set_property(SOURCE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/Font.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/Font.cpp")
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/VGui1FontServices.cpp")
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/macos/FontProvider.cpp")
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/native/VGui1MacFontProvider.cpp")
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/native/VGui1NativeFontFace.cpp")
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/native/VGui1FixedSysFontFace.cpp")
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/native/VGui1LegacyRaster.cpp")
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/common/mac_settings_store.cpp")
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/native/MacFontDiscovery.cpp")
  cse_link_native_font_services(vgui)
elseif(CSE_TARGET_OS STREQUAL linux)
  # The Linux dedicated server reuses the SDL App/Surface backend. It never draws
  # VGUI1 text, so its font provider and settings store hold no native state.
  set_property(SOURCE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/App.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  set_property(SOURCE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/Surface.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  set_property(SOURCE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/Font.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(vgui PRIVATE
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/macos/App.cpp"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/macos/Surface.cpp"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/Font.cpp"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/VGui1FontServices.cpp"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/linux/FontProvider.cpp"
    "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/native/VGui1LegacyRaster.cpp"
    "${CSE_SDK_DIR}/common/linux_settings_store.cpp"
  )
endif()
if(NOT WIN32)
  set_property(SOURCE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/win32/Debug.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(vgui PRIVATE "${CSE_SDK_DIR}/utils/vgui/lib-src/vgui/posix/Debug.cpp")
endif()

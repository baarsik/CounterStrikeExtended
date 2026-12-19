# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(hlds EXECUTABLE "hlds")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(hlds PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/fp:precise>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Gy>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/analyze>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/analyze:external->")
  set_property(TARGET hlds PROPERTY CXX_STANDARD 17)
  target_compile_definitions(hlds PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    WIN32
    _WINDOWS
    CLIENT_DLL
    HLDS_LAUNCHER
    UTL_ENGINE_ASSERTS
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS)
  target_include_directories(hlds PRIVATE
    "${CSE_SDK_DIR}/dedicated"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(TARGET hlds APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(hlds PRIVATE
    /OPT:REF
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    /LARGEADDRESSAWARE
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    "/EXPORT:CreateInterface,@1"
    /INCREMENTAL:NO
    /MANIFEST:NO
    "$<$<CONFIG:Debug>:/MAP:${CMAKE_BINARY_DIR}/symbols/Debug/hlds.map>")
  target_link_libraries(hlds PRIVATE ws2_32.lib winmm.lib user32.lib advapi32.lib shell32.lib)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/mem.c" PROPERTY LANGUAGE CXX)
  target_link_options(hlds PRIVATE
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/MAP:${CMAKE_BINARY_DIR}/symbols/Release/hlds.map>")
  set_property(SOURCE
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
    APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/mem.c" APPEND PROPERTY COMPILE_OPTIONS /EHsc /TP)
else()
  target_compile_features(hlds PRIVATE cxx_std_17)
  target_compile_options(hlds PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(hlds PRIVATE OSX POSIX)
  else()
    target_compile_definitions(hlds PRIVATE POSIX)
  endif()
  if(APPLE)
    target_link_options(hlds PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(hlds PRIVATE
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
  target_compile_definitions(hlds PRIVATE "$<$<CONFIG:Debug>:_DEBUG>" CLIENT_DLL HLDS_LAUNCHER UTL_ENGINE_ASSERTS)
  target_include_directories(hlds PRIVATE
    "${CSE_SDK_DIR}/dedicated"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(SOURCE "${CSE_SDK_DIR}/engine/mem.c" PROPERTY LANGUAGE CXX)
  set_property(SOURCE "${CSE_SDK_DIR}/common/TextEntryClipboard.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
endif()
cse_runtime_directory(hlds "")
if(APPLE)
  cse_link_sdl3(hlds Debug)
  cse_link_sdl3(hlds Release)
elseif(CSE_TARGET_OS STREQUAL linux)
  target_link_libraries(hlds PRIVATE "${CMAKE_DL_LIBS}")
endif()
if(APPLE)
  cse_runtime_assets(hlds "platform/Admin"
    "${CSE_SDK_DIR}/deploy/platform/Admin/Admin.html"
    "${CSE_SDK_DIR}/deploy/platform/Admin/BanPanel.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/CreateMultiplayerGameServerPage.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/DialogAddBan.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/DialogCvarChange.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/DialogGamePanelInfo.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/GamePanelInfo.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/GraphPanel.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/MainServerConfig.vdf"
    "${CSE_SDK_DIR}/deploy/platform/Admin/MapCycleEditDialog.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/PlayerPanel.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/RawLogPanel.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/ServerConfigPanel.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/VarEditDialog_ComboBox.res"
    "${CSE_SDK_DIR}/deploy/platform/Admin/VarEditDialog_String.res"
  )
endif()

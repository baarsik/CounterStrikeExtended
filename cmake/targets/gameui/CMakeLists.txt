# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(gameui SHARED "GameUI")
if(APPLE AND CSE_ENABLE_METAL)
  target_compile_definitions(gameui PRIVATE CSE_ENABLE_METAL=1)
endif()
target_compile_definitions(gameui PRIVATE "CSE_ENABLE_ZBOT=$<BOOL:${CSE_ENABLE_ZBOT}>")
cse_zbot_assets(gameui)
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(gameui PRIVATE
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
  set_property(TARGET gameui PROPERTY CXX_STANDARD 17)
  target_compile_definitions(gameui PRIVATE
    "$<$<CONFIG:Debug>:_DEBUG>"
    WIN32
    _WINDOWS
    GAMEUI_DLL
    CLIENT_DLL
    UTL_ENGINE_ASSERTS
    _ITERATOR_DEBUG_LEVEL=0
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS)
  target_include_directories(gameui PRIVATE
    "${CSE_SDK_DIR}/GameUI"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(TARGET gameui APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(gameui PRIVATE
    "$<$<CONFIG:Release>:/OPT:ICF>"
    /OPT:REF
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    /LARGEADDRESSAWARE
    "$<$<CONFIG:Release>:/RELEASE>"
    "/MACHINE:${CSE_MSVC_MACHINE}"
    /SUBSYSTEM:WINDOWS
    /INCREMENTAL:NO)
  target_sources(gameui PRIVATE "${CSE_ROOT}/cmake/exports/win32/GameUI.def")
  cse_link_steam(gameui Debug)
  target_link_libraries(gameui PRIVATE user32.lib)
  cse_link_sdl3(gameui Debug)
  cse_link_steam(gameui Release)
  cse_link_sdl3(gameui Release)
  set_property(SOURCE
    "${CSE_SDK_DIR}/common/steam_service.cpp"
    "${CSE_SDK_DIR}/GameUI/AudioDeviceChoice.cpp"
    "${CSE_SDK_DIR}/GameUI/BackgroundMenuButton.cpp"
    "${CSE_SDK_DIR}/GameUI/BasePanel.cpp"
    "${CSE_SDK_DIR}/GameUI/BitmapButton.cpp"
    "${CSE_SDK_DIR}/GameUI/BitmapImagePanel.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerBaseFrame.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerBotFrame.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerBox.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerDefinitions.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerGame.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerGameTasks.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerMapFrame.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerProfile.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerProfileButton.cpp"
    "${CSE_SDK_DIR}/GameUI/CareerProfileFrame.cpp"
    "${CSE_SDK_DIR}/GameUI/ChangeGameDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/CDKeyEntryDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/CommandCheckButton.cpp"
    "${CSE_SDK_DIR}/GameUI/ContentControlDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/CreateMultiplayerGameBotPage.cpp"
    "${CSE_SDK_DIR}/GameUI/CreateMultiplayerGameDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/CreateMultiplayerGameGameplayPage.cpp"
    "${CSE_SDK_DIR}/GameUI/CreateMultiplayerGameServerPage.cpp"
    "${CSE_SDK_DIR}/GameUI/CvarLatch.cpp"
    "${CSE_SDK_DIR}/GameUI/CvarNegateCheckButton.cpp"
    "${CSE_SDK_DIR}/GameUI/CvarSlider.cpp"
    "${CSE_SDK_DIR}/GameUI/CvarTextEntry.cpp"
    "${CSE_SDK_DIR}/GameUI/CvarToggleCheckButton.cpp"
    "${CSE_SDK_DIR}/GameUI/DemoEditDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/DemoEventsDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/DemoPlayerDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/DemoPlayerFileDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/DottedLabel.cpp"
    "${CSE_SDK_DIR}/GameUI/GameConsole.cpp"
    "${CSE_SDK_DIR}/GameUI/GameConsoleDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/GameUI_Interface.cpp"
    "${CSE_SDK_DIR}/GameUI/HelpDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/ImageButton.cpp"
    "${CSE_SDK_DIR}/GameUI/KeyToggleCheckButton.cpp"
    "${CSE_SDK_DIR}/GameUI/LabeledCommandComboBox.cpp"
    "${CSE_SDK_DIR}/GameUI/labelslidercombo.cpp"
    "${CSE_SDK_DIR}/GameUI/LoadGameDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/LoadingDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/ModInfo.cpp"
    "${CSE_SDK_DIR}/GameUI/MultiplayerAdvancedDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/MusicManager.cpp"
    "${CSE_SDK_DIR}/GameUI/NewGameDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsFormPage.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsSubAdvanced.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsSubAudio.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsSubMouse.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsSubVideo.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsSubVoice.cpp"
    "${CSE_SDK_DIR}/GameUI/PanelListPanel.cpp"
    "${CSE_SDK_DIR}/GameUI/PlayerListDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/RefreshSteamLogin.cpp"
    "${CSE_SDK_DIR}/GameUI/RunGameEngine.cpp"
    "${CSE_SDK_DIR}/GameUI/SaveGameDialog.cpp"
    "${CSE_SDK_DIR}/GameUI/ScriptObject.cpp"
    "${CSE_SDK_DIR}/GameUI/Sys_Utils.cpp"
    "${CSE_SDK_DIR}/GameUI/Taskbar.cpp"
    "${CSE_SDK_DIR}/GameUI/TaskButton.cpp"
    "${CSE_SDK_DIR}/GameUI/TextEntryBox.cpp"
    "${CSE_SDK_DIR}/GameUI/vcontrolslistpanel.cpp"
    "${CSE_SDK_DIR}/GameUI/VGuiSystemModuleLoader.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/AnimatingImagePanel.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/BitmapImagePanel.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/BuildGroup.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/BuildModeDialog.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Button.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/CheckButton.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/ComboBox.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/controls.cpp"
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
    "${CSE_SDK_DIR}/vgui2/controls/PanelHorizListPanel.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/PanelListPanel.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/ProgressBar.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/PropertyDialog.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/PropertyPage.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/PropertySheet.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/QueryBox.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/RadioButton.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/RichText.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/ScrollBar.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/ScrollBarSlider.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/SectionedListPanel.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Slider.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/TextEntry.cpp"
    "${CSE_SDK_DIR}/common/TextEntryClipboard.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/TextImage.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/ToggleButton.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/Tooltip.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/URLLabel.cpp"
    "${CSE_SDK_DIR}/engine/interface.cpp"
    "${CSE_SDK_DIR}/public/checksum_md5.cpp"
    "${CSE_SDK_DIR}/engine/utlbuffer.cpp"
    "${CSE_SDK_DIR}/engine/utlsymbol.cpp"
    "${CSE_SDK_DIR}/engine/BaseSystemModule.cpp"
    "${CSE_SDK_DIR}/common/ObjectList.cpp"
    "${CSE_SDK_DIR}/cstrike/common/parsemsg.cpp"
    "${CSE_SDK_DIR}/cstrike/common/Random.cpp"
    "${CSE_SDK_DIR}/cstrike/game_shared/shared_util.cpp"
    "${CSE_SDK_DIR}/cstrike/game_shared/bot/bot_profile.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/weapontype.cpp"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/DirectorCmd.cpp"
    "${CSE_SDK_DIR}/HLTV/common/byteorder.cpp"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/BitBuffer.cpp"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/common.cpp"
    "${CSE_SDK_DIR}/public/characterset.cpp"
    "${CSE_SDK_DIR}/vgui2/src/public/filesystem_helpers.cpp"
    "${CSE_SDK_DIR}/engine/KeyValues.cpp"
    "${CSE_SDK_DIR}/engine/MemPool.cpp"
    "${CSE_SDK_DIR}/engine/controls.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  set_property(SOURCE
    "${CSE_SDK_DIR}/GameUI/LogoFile.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsSubKeyboard.cpp"
    "${CSE_SDK_DIR}/GameUI/OptionsSubMultiplayer.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /EHsc "$<$<CONFIG:Debug>:/Ob1>")
  set_property(SOURCE "${CSE_SDK_DIR}/common/ObjectList.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common"
    "${CSE_SDK_DIR}/GameUI"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(SOURCE "${CSE_SDK_DIR}/cstrike/game_shared/bot/bot_profile.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/cstrike/game_shared"
    "${CSE_SDK_DIR}/cstrike/game_shared/bot"
    "${CSE_SDK_DIR}/GameUI"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(SOURCE
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/DirectorCmd.cpp"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/BitBuffer.cpp"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/common.cpp"
    APPEND PROPERTY INCLUDE_DIRECTORIES
      "${CSE_SDK_DIR}/HLTV/DemoPlayer/private"
      "${CSE_SDK_DIR}/GameUI"
      "${CSE_SDK_DIR}/cstrike/common"
      "${CSE_SDK_DIR}/cstrike/public"
      "${CSE_SDK_DIR}/vgui2/controls"
      "${CSE_SDK_DIR}/cl_dll"
      "${CSE_SDK_DIR}/engine"
      "${CSE_SDK_DIR}/vgui2/src/public"
      "${CSE_SDK_DIR}/common"
      "${CSE_SDK_DIR}/public"
      "${CSE_SDK_DIR}/pm_shared"
      "${CSE_SDK_DIR}/game_shared"
      "${CSE_SDK_DIR}/external"
      "${CSE_SDK_DIR}"
      "${CSE_SDK_DIR}/external/SDL3/include")
else()
  target_compile_features(gameui PRIVATE cxx_std_17)
  target_compile_options(gameui PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(gameui PRIVATE OSX POSIX)
    target_link_options(gameui PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(gameui PRIVATE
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
  target_compile_definitions(gameui PRIVATE "$<$<CONFIG:Debug>:_DEBUG>" GAMEUI_DLL CLIENT_DLL UTL_ENGINE_ASSERTS)
  target_include_directories(gameui PRIVATE
    "${CSE_SDK_DIR}/GameUI"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/external/SDL3/include")
  cse_link_steam(gameui Debug)
  cse_link_sdl3(gameui Debug)
  cse_link_steam(gameui Release)
  cse_link_sdl3(gameui Release)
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
  set_property(SOURCE "${CSE_SDK_DIR}/common/ObjectList.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common"
    "${CSE_SDK_DIR}/GameUI"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(SOURCE "${CSE_SDK_DIR}/cstrike/game_shared/bot/bot_profile.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/cstrike/game_shared"
    "${CSE_SDK_DIR}/cstrike/game_shared/bot"
    "${CSE_SDK_DIR}/GameUI"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/external"
    "${CSE_SDK_DIR}"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(SOURCE
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/DirectorCmd.cpp"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/BitBuffer.cpp"
    "${CSE_SDK_DIR}/HLTV/DemoPlayer/private/HLTV/common/common.cpp"
    APPEND PROPERTY INCLUDE_DIRECTORIES
      "${CSE_SDK_DIR}/HLTV/DemoPlayer/private"
      "${CSE_SDK_DIR}/GameUI"
      "${CSE_SDK_DIR}/cstrike/common"
      "${CSE_SDK_DIR}/cstrike/public"
      "${CSE_SDK_DIR}/vgui2/controls"
      "${CSE_SDK_DIR}/cl_dll"
      "${CSE_SDK_DIR}/engine"
      "${CSE_SDK_DIR}/vgui2/src/public"
      "${CSE_SDK_DIR}/common"
      "${CSE_SDK_DIR}/public"
      "${CSE_SDK_DIR}/pm_shared"
      "${CSE_SDK_DIR}/game_shared"
      "${CSE_SDK_DIR}/external"
      "${CSE_SDK_DIR}"
      "${CSE_SDK_DIR}/external/SDL3/include")
endif()
target_link_libraries(gameui PRIVATE tier0)
cse_runtime_directory(gameui "valve/cl_dlls")
target_include_directories(gameui PRIVATE "${CMAKE_BINARY_DIR}/localization/include")
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  target_link_libraries(gameui PRIVATE ws2_32.lib)
endif()

# Shared image codec uses the same CRT as this module.
cse_link_webp(gameui)
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()

# Server address SRV lookups use the platform DNS client.
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/common/server_dns_srv.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
endif()
if(WIN32)
  target_link_libraries(gameui PRIVATE dnsapi.lib)
else()
  target_link_libraries(gameui PRIVATE resolv)
endif()

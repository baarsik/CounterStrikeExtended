# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../ClangNonfatalWarnings.cmake")
target_sources(gameui PRIVATE
  "${CSE_SDK_DIR}/common/image_codec.cpp"
  "${CSE_SDK_DIR}/common/interface_language_preference.cpp"
  "${CSE_SDK_DIR}/GameUI/OptionsSubInterface.cpp"
  "${CSE_SDK_DIR}/GameUI/OptionsFormPage.cpp"
  "${CSE_SDK_DIR}/GameUI/AudioDeviceChoice.cpp"
  "${CSE_SDK_DIR}/GameUI/HudRadarDialog.cpp"
  "${CSE_SDK_DIR}/common/steam_service.cpp"
  "${CSE_SDK_DIR}/common/server_dns_srv.cpp"
  "${CSE_SDK_DIR}/GameUI/BackgroundMenuButton.cpp"
  "${CSE_SDK_DIR}/GameUI/BasePanel.cpp"
  "${CSE_SDK_DIR}/GameUI/BitmapButton.cpp"
  "${CSE_SDK_DIR}/GameUI/BitmapImagePanel.cpp"
  "${CSE_SDK_DIR}/GameUI/BotSettings.cpp"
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
  "${CSE_SDK_DIR}/GameUI/LanguagePresentation.cpp"
  "${CSE_SDK_DIR}/GameUI/HelpDialog.cpp"
  "${CSE_SDK_DIR}/GameUI/ImageButton.cpp"
  "${CSE_SDK_DIR}/GameUI/KeyToggleCheckButton.cpp"
  "${CSE_SDK_DIR}/GameUI/LabeledCommandComboBox.cpp"
  "${CSE_SDK_DIR}/GameUI/labelslidercombo.cpp"
  "${CSE_SDK_DIR}/GameUI/LoadGameDialog.cpp"
  "${CSE_SDK_DIR}/GameUI/LoadingDialog.cpp"
  "${CSE_SDK_DIR}/GameUI/LogoFile.cpp"
  "${CSE_SDK_DIR}/GameUI/ModInfo.cpp"
  "${CSE_SDK_DIR}/GameUI/MultiplayerAdvancedDialog.cpp"
  "${CSE_SDK_DIR}/GameUI/MusicManager.cpp"
  "${CSE_SDK_DIR}/GameUI/NewGameDialog.cpp"
  "${CSE_SDK_DIR}/GameUI/OptionsDialog.cpp"
  "${CSE_SDK_DIR}/GameUI/OptionsSubAdvanced.cpp"
  "${CSE_SDK_DIR}/GameUI/OptionsSubAudio.cpp"
  "${CSE_SDK_DIR}/GameUI/OptionsSubKeyboard.cpp"
  "${CSE_SDK_DIR}/GameUI/OptionsSubMouse.cpp"
  "${CSE_SDK_DIR}/GameUI/OptionsSubMultiplayer.cpp"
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
)
if(NOT WIN32)
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp")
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
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/vgui2/controls/TestScriptController.cpp")
endif()
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserModel.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserModel.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserModel.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserConfig.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserConfig.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserConfig.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(gameui PRIVATE
    "${CSE_SDK_DIR}/GameUI/native/ServerBrowserMasterserverQuery.cpp"
    "${CSE_SDK_DIR}/GameUI/native/ServerBrowserSettingsDialog.cpp")
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserPresentation.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserPresentation.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserPresentation.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserConnection.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserConnection.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserConnection.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserDetails.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserDetails.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserDetails.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserDialog.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserDialog.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserDialog.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserModule.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserModule.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/GameUI/native/ServerBrowserModule.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  set_property(SOURCE "${CSE_SDK_DIR}/engine/BaseSystemModule.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
endif()

if(APPLE)
  target_sources(gameui PRIVATE "${CSE_SDK_DIR}/common/mac_settings_store.cpp")
  target_link_libraries(gameui PRIVATE "-framework CoreFoundation")
endif()

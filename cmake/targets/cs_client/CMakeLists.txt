# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(cs_client SHARED "client")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(cs_client PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O2>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/GR>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Gy>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Oi>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP4>")
  set_property(TARGET cs_client PROPERTY CXX_STANDARD 17)
  target_compile_definitions(cs_client PRIVATE
    CLIENT_DLL
    HL_DLL
    "$<$<CONFIG:Debug>:_DEBUG>"
    WIN32
    _WINDOWS
    CLIENT_WEAPONS
    _ITERATOR_DEBUG_LEVEL=0
    _CRT_SECURE_NO_WARNINGS
    _CRT_NONSTDC_NO_WARNINGS
    UTL_ENGINE_ASSERTS)
  target_include_directories(cs_client PRIVATE
    "${CSE_SDK_DIR}/external/SDL3/include"
    "${CSE_SDK_DIR}/external/steamworks"
    "${CSE_SDK_DIR}/cstrike/engine"
    "${CSE_SDK_DIR}/cstrike/dlls"
    "${CSE_SDK_DIR}/cstrike/cl_dll"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hl"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/pm_shared"
    "${CSE_SDK_DIR}/cstrike/game_shared"
    "${CSE_SDK_DIR}/cstrike/game_shared/bot"
    "${CSE_SDK_DIR}/cstrike/public/vgui_controls"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/cstrike/public/vgui"
    "${CSE_SDK_DIR}/cstrike/public/game_controls"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls"
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/game_shared/bot"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/external")
  set_property(TARGET cs_client APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(cs_client PRIVATE
    "$<$<CONFIG:Debug>:/DEBUG>"
    "$<$<CONFIG:Release>:/OPT:ICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG>"
    /WX
    /SUBSYSTEM:WINDOWS
    /INCREMENTAL:NO)
  cse_game_module_exports(cs_client "${CSE_ROOT}/cmake/exports/win32/cstrike_cdll.def" "${CSE_ROOT}/cmake/exports/cs_client.def")
  cse_link_sdl3(cs_client Debug)
  cse_link_steam(cs_client Debug)
  cse_link_sdl3(cs_client Release)
  cse_link_steam(cs_client Release)
  set_property(SOURCE
    "${CSE_SDK_DIR}/cstrike/cl_dll/ev_common.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hl/hl_baseentity.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hl/hl_events.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hl/hl_objects.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hl/hl_weapons.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/studio_util.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/ev_hldm.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/backgroundpanel.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/basecareermenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/buymenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/buysubmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/CareerBox.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/careermatchendmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/careerroundendmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/counterstrikeviewport.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/counterstrikeviewport_interface.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/creditsmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/CSProgressBar.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/cstrikeclassmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/cstrikeclientscoreboard.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/cstrikespectatorgui.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/cstriketeammenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/inputw32.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/message.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/buypreset_editmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/buypreset_listbox.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/buypreset_mainmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/buypresetimageinfo.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI/buypresetpanel.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/ammo.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/ammo_secondary.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/ammohistory.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/battery.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/cdll_int.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/com_weapons.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/death.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/demo.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/entity.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/events.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/flashlight.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/GameStudioModelRenderer.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/geiger.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/health.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hud.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hud_iga.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hud_msg.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hud_redraw.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hud_spectator.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hud_update.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hud_vgui2print.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/in_camera.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/input.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/interpolation.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/menu.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/nightvision.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/saytext.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/ScenarioStatus.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/SniperScope.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/status_icons.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/statusbar.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/StudioModelRenderer.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/text_message.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/train.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/tri.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/util.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/view.cpp"
    "${CSE_SDK_DIR}/public/cse_server_hud.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/match_hud_model.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/z_weather.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/buy_preset_debug.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/buy_presets.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/buy_preset_weapon_info.cpp"
    "${CSE_SDK_DIR}/cstrike/cl_dll/buy_preset.cpp"
    "${CSE_SDK_DIR}/cstrike/public/interface.cpp"
    "${CSE_SDK_DIR}/cstrike/public/checksum_crc.cpp"
    "${CSE_SDK_DIR}/cstrike/common/steamid.cpp"
    "${CSE_SDK_DIR}/cstrike/common/parsemsg.cpp"
    "${CSE_SDK_DIR}/cstrike/common/Random.cpp"
    "${CSE_SDK_DIR}/cstrike/game_shared/voice_status_hud.cpp"
    "${CSE_SDK_DIR}/cstrike/game_shared/shared_util.cpp"
    "${CSE_SDK_DIR}/cstrike/game_shared/voice_banmgr.cpp"
    "${CSE_SDK_DIR}/cstrike/game_shared/voice_status.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_ak47.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_aug.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_awp.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_c4.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_deagle.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_elite.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_famas.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_fiveseven.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_flashbang.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_g3sg1.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_galil.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_glock18.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_hegrenade.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_knife.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_m249.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_m3.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_m4a1.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_mac10.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_mp5navy.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_p228.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_p90.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_scout.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_sg550.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_sg552.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_smokegrenade.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_tmp.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_ump45.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_usp.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/wpn_shared/wpn_xm1014.cpp"
    "${CSE_SDK_DIR}/cstrike/dlls/weapontype.cpp"
    "${CSE_SDK_DIR}/cstrike/pm_shared/pm_debug.c"
    "${CSE_SDK_DIR}/cstrike/pm_shared/pm_math.c"
    "${CSE_SDK_DIR}/cstrike/pm_shared/pm_shared.c"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/BitmapImagePanel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/BuildGroup.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/Button.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/ComboBox.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/controls.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/EditablePanel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/FocusNavGroup.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/Frame.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/ImageList.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/ImagePanel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/Label.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/Menu.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/MenuButton.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/MenuItem.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/MessageBox.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/Panel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/ProgressBar.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/RadioButton.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/RichText.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/ScrollBar.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/ScrollBarSlider.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/SectionedListPanel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/TextEntry.cpp"
    "${CSE_SDK_DIR}/common/TextEntryClipboard.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/TextImage.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/ToggleButton.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/Tooltip.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/URLLabel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/WizardPanel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/WizardSubPanel.cpp"
    "${CSE_SDK_DIR}/cstrike/public/KeyValues.cpp"
    "${CSE_SDK_DIR}/cstrike/public/UtlBuffer.cpp"
    "${CSE_SDK_DIR}/cstrike/public/utlsymbol.cpp"
    "${CSE_SDK_DIR}/cstrike/public/MemPool.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/AnimatingImagePanel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/BuildModeDialog.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/CheckButton.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/Divider.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/HTML.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/Image.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/PanelListPanel.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls/QueryBox.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/classmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/ClientScoreBoardDialog.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/CreateCommandMenu.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/SpectatorGUI.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/teammenu.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/vgui_avatarimage.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/vgui_TeamFortressViewport.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/vgui_TeamFortressViewport_msgs.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/vguitextwindow.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/clientmotd.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/commandmenu.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/TutorWindowManager.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/TutorStateWindow.cpp"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls/TutorTextWindow.cpp"
    "${CSE_SDK_DIR}/common/steam_service.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  target_compile_features(cs_client PRIVATE cxx_std_17)
  target_compile_options(cs_client PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(cs_client PRIVATE OSX POSIX)
    target_link_options(cs_client PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(cs_client PRIVATE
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
  target_compile_definitions(cs_client PRIVATE
    CLIENT_DLL
    HL_DLL
    "$<$<CONFIG:Debug>:_DEBUG>"
    CLIENT_WEAPONS
    UTL_ENGINE_ASSERTS)
  target_include_directories(cs_client PRIVATE
    "${CSE_SDK_DIR}/external/SDL3/include"
    "${CSE_SDK_DIR}/external/steamworks"
    "${CSE_SDK_DIR}/cstrike/engine"
    "${CSE_SDK_DIR}/cstrike/dlls"
    "${CSE_SDK_DIR}/cstrike/cl_dll"
    "${CSE_SDK_DIR}/cstrike/cl_dll/hl"
    "${CSE_SDK_DIR}/cstrike/cl_dll/VGUI"
    "${CSE_SDK_DIR}/cstrike/common"
    "${CSE_SDK_DIR}/cstrike/pm_shared"
    "${CSE_SDK_DIR}/cstrike/game_shared"
    "${CSE_SDK_DIR}/cstrike/game_shared/bot"
    "${CSE_SDK_DIR}/cstrike/public/vgui_controls"
    "${CSE_SDK_DIR}/cstrike/public"
    "${CSE_SDK_DIR}/cstrike/public/vgui"
    "${CSE_SDK_DIR}/cstrike/public/game_controls"
    "${CSE_SDK_DIR}/cstrike/vgui2/controls"
    "${CSE_SDK_DIR}/cstrike/vgui2/game_controls"
    "${CSE_SDK_DIR}/dlls"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/game_shared"
    "${CSE_SDK_DIR}/game_shared/bot"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/vgui2/controls"
    "${CSE_SDK_DIR}/vgui2/src/public"
    "${CSE_SDK_DIR}/external")
  cse_link_sdl3(cs_client Debug)
  cse_link_steam(cs_client Debug)
  cse_link_sdl3(cs_client Release)
  cse_link_steam(cs_client Release)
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
cse_runtime_directory(cs_client "cstrike/cl_dlls")

# Shared image codec uses the same CRT as this module.
cse_link_webp(cs_client)
# Use the runtime's pinned Expat provider on each supported architecture.
set(form_xml_prefix "${CSE_SDK_DIR}/external/installed/x86-windows-static-md")
cse_link_import(cs_client Debug "${form_xml_prefix}/debug/lib/libexpatdMD.lib")
cse_link_import(cs_client Release "${form_xml_prefix}/lib/libexpatMD.lib")
cse_target_dependency_include(cs_client Debug "${form_xml_prefix}/include")
cse_target_dependency_include(cs_client Release "${form_xml_prefix}/include")
target_compile_definitions(cs_client PRIVATE XML_STATIC)
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE "${CSE_SDK_DIR}/common/image_codec.cpp" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()

# The platform random source and native file streams can report failures with C++ exceptions.
foreach(cse_forms_source IN ITEMS server_form_client.cpp server_form_cache.cpp)
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/cstrike/cl_dll/${cse_forms_source}" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/cstrike/cl_dll/${cse_forms_source}" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
  endif()
endforeach()

# The native radar uses std::span, ranges and the same SDL3 provider as the client.
get_target_property(cse_cs_sources cs_client SOURCES)
foreach(cse_cs_source IN LISTS cse_cs_sources)
  if(cse_cs_source MATCHES "/nextclient/.*[.]cpp$")
    if(MSVC)
      set_property(SOURCE "${cse_cs_source}" APPEND PROPERTY COMPILE_OPTIONS /std:c++20 /EHsc)
    else()
      set_property(SOURCE "${cse_cs_source}" APPEND PROPERTY COMPILE_OPTIONS -std=c++20 -fexceptions)
    endif()
  endif()
endforeach()
target_include_directories(cs_client PRIVATE
  "${CSE_SDK_DIR}/cstrike/cl_dll/nextclient"
  "${CSE_SDK_DIR}/cstrike/cl_dll/nextclient/include")

set(cse_radar_root "${CSE_SDK_DIR}/cstrike/cl_dll/nextclient")
file(READ "${cse_radar_root}/shaders/radar.vert" CSE_RADAR_SHADER_0)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cse_radar_root}/shaders/radar.vert")
file(READ "${cse_radar_root}/shaders/radar_mask.frag" CSE_RADAR_SHADER_1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cse_radar_root}/shaders/radar_mask.frag")
file(READ "${cse_radar_root}/shaders/radar_prim.frag" CSE_RADAR_SHADER_2)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cse_radar_root}/shaders/radar_prim.frag")
file(READ "${cse_radar_root}/shaders/radar_prim.vert" CSE_RADAR_SHADER_3)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${cse_radar_root}/shaders/radar_prim.vert")
configure_file("${cse_radar_root}/RadarShaders.h.in" "${CMAKE_CURRENT_BINARY_DIR}/radar-generated/RadarShaders.h" @ONLY)
target_include_directories(cs_client PRIVATE "${CMAKE_CURRENT_BINARY_DIR}/radar-generated")

# Keep the map corrections alongside the runtime, including custom output roots.
set(cse_radar_resource_root "${CSE_SDK_DIR}/deploy/radar")
set(cse_radar_resources
  cstrike/overviews/radar_ab.txt
  cstrike/overviews/awp_assault_layers.txt
  cstrike/overviews/cs_747_layers.txt
  cstrike/overviews/cs_assault_layers.txt)
foreach(resource IN LISTS cse_radar_resources)
  set_property(TARGET cs_client APPEND PROPERTY CSE_QUERY_RESOURCE_SOURCES "${cse_radar_resource_root}/${resource}")
  set_property(TARGET cs_client APPEND PROPERTY CSE_QUERY_RESOURCE_DESTINATIONS "${resource}")
endforeach()
if(NOT DEFINED CSE_QUERY_OS)
  add_custom_target(cse_radar_runtime_assets
    COMMAND "${CMAKE_COMMAND}" "-DCSE_RADAR_SOURCE=${cse_radar_resource_root}"
      "-DCSE_RADAR_OUTPUT=${CSE_OUTPUT_DIRECTORY}"
      -P "${CMAKE_CURRENT_LIST_DIR}/../../StageRadarResources.cmake"
    COMMENT "Staging advanced radar map corrections" VERBATIM)
  add_dependencies(cs_client cse_radar_runtime_assets)
endif()

# The match bar asks servers for mp_c4timer over UDP.
if(WIN32)
  target_link_libraries(cs_client PRIVATE ws2_32.lib)
endif()

# Killfeed status icons are loaded by name from cstrike/sprites/killfeed/.
set(cse_killfeed_resource_root "${CSE_SDK_DIR}/deploy/killfeed")
file(GLOB_RECURSE cse_killfeed_resources CONFIGURE_DEPENDS RELATIVE "${cse_killfeed_resource_root}"
  "${cse_killfeed_resource_root}/cstrike/*")
foreach(resource IN LISTS cse_killfeed_resources)
  set_property(TARGET cs_client APPEND PROPERTY CSE_QUERY_RESOURCE_SOURCES "${cse_killfeed_resource_root}/${resource}")
  set_property(TARGET cs_client APPEND PROPERTY CSE_QUERY_RESOURCE_DESTINATIONS "${resource}")
endforeach()
if(NOT DEFINED CSE_QUERY_OS)
  add_custom_target(cse_killfeed_runtime_assets
    COMMAND "${CMAKE_COMMAND}" "-DCSE_KILLFEED_SOURCE=${cse_killfeed_resource_root}"
      "-DCSE_KILLFEED_OUTPUT=${CSE_OUTPUT_DIRECTORY}"
      -P "${CMAKE_CURRENT_LIST_DIR}/../../StageKillfeedResources.cmake"
    COMMENT "Staging killfeed status icons" VERBATIM)
  add_dependencies(cs_client cse_killfeed_runtime_assets)
endif()

# Match bar and server HUD icons are loaded by name from cstrike/gfx/cse_hud/; the killfeed staging script copies
# any deploy tree's cstrike/ files.
set(cse_hud_resource_root "${CSE_SDK_DIR}/deploy/hud")
file(GLOB_RECURSE cse_hud_resources CONFIGURE_DEPENDS RELATIVE "${cse_hud_resource_root}"
  "${cse_hud_resource_root}/cstrike/*")
foreach(resource IN LISTS cse_hud_resources)
  set_property(TARGET cs_client APPEND PROPERTY CSE_QUERY_RESOURCE_SOURCES "${cse_hud_resource_root}/${resource}")
  set_property(TARGET cs_client APPEND PROPERTY CSE_QUERY_RESOURCE_DESTINATIONS "${resource}")
endforeach()
if(NOT DEFINED CSE_QUERY_OS)
  add_custom_target(cse_hud_runtime_assets
    COMMAND "${CMAKE_COMMAND}" "-DCSE_KILLFEED_SOURCE=${cse_hud_resource_root}"
      "-DCSE_KILLFEED_OUTPUT=${CSE_OUTPUT_DIRECTORY}"
      -P "${CMAKE_CURRENT_LIST_DIR}/../../StageKillfeedResources.cmake"
    COMMENT "Staging match bar and server HUD icons" VERBATIM)
  add_dependencies(cs_client cse_hud_runtime_assets)
endif()

# Authoritative CMake build definition; edit this file directly.
include("${CMAKE_CURRENT_LIST_DIR}/../../ClangNonfatalWarnings.cmake")
target_sources(hw_engine PRIVATE
  "${CSE_SDK_DIR}/common/image_codec.cpp"
  "${CSE_SDK_DIR}/common/interface_language_preference.cpp"
  "${CSE_SDK_DIR}/engine/localization.cpp"
  "${CSE_SDK_DIR}/engine/tmessage_localization.cpp"
  "${CSE_SDK_DIR}/common/steam_service.cpp"
  "${CSE_SDK_DIR}/common/server_dns_srv.cpp"
  "${CSE_SDK_DIR}/public/cse_feature_file.cpp"
  "${CSE_SDK_DIR}/public/cse_feature_table.cpp"
  "${CSE_SDK_DIR}/public/cse_features.cpp"
  "${CSE_SDK_DIR}/public/cse_fog.cpp"
  "${CSE_SDK_DIR}/public/cse_messages.cpp"
  "${CSE_SDK_DIR}/engine/automation/Automation.cpp"
  "${CSE_SDK_DIR}/engine/automation/step_queue.cpp"
  "${CSE_SDK_DIR}/engine/BaseSystemModule.cpp"
  "${CSE_SDK_DIR}/engine/bitmap_win.cpp"
  "${CSE_SDK_DIR}/engine/buildnum.cpp"
  "${CSE_SDK_DIR}/engine/cd.cpp"
  "${CSE_SDK_DIR}/engine/mpg123_decoder.cpp"
  "${CSE_SDK_DIR}/engine/mpg123_music.cpp"
  "${CSE_SDK_DIR}/engine/cdll_exp.cpp"
  "${CSE_SDK_DIR}/engine/cdll_int.cpp"
  "${CSE_SDK_DIR}/engine/chase.cpp"
  "${CSE_SDK_DIR}/engine/CircularBuffer.cpp"
  "${CSE_SDK_DIR}/engine/cl_clock.cpp"
  "${CSE_SDK_DIR}/engine/client_clock_policy.h"
  "${CSE_SDK_DIR}/engine/cl_demo.cpp"
  "${CSE_SDK_DIR}/engine/cl_draw.cpp"
  "${CSE_SDK_DIR}/engine/cl_ents.cpp"
  "${CSE_SDK_DIR}/engine/cl_extrap.cpp"
  "${CSE_SDK_DIR}/engine/entity_interpolation_policy.h"
  "${CSE_SDK_DIR}/engine/private_address.h"
  "${CSE_SDK_DIR}/engine/cl_main.cpp"
  "${CSE_SDK_DIR}/engine/cl_parse.cpp"
  "${CSE_SDK_DIR}/engine/image_consistency.cpp"
  "${CSE_SDK_DIR}/engine/cl_parsefn.cpp"
  "${CSE_SDK_DIR}/engine/cl_pmove.cpp"
  "${CSE_SDK_DIR}/engine/cl_pred.cpp"
  "${CSE_SDK_DIR}/engine/cl_spectator.cpp"
  "${CSE_SDK_DIR}/engine/cl_tent.cpp"
  "${CSE_SDK_DIR}/engine/cmd.cpp"
  "${CSE_SDK_DIR}/engine/cmodel.cpp"
  "${CSE_SDK_DIR}/engine/com_custom.cpp"
  "${CSE_SDK_DIR}/engine/console.cpp"
  "${CSE_SDK_DIR}/engine/crc.cpp"
  "${CSE_SDK_DIR}/engine/cvar.cpp"
  "${CSE_SDK_DIR}/engine/czmodelcheck.cpp"
  "${CSE_SDK_DIR}/engine/decals.cpp"
  "${CSE_SDK_DIR}/engine/delta.cpp"
  "${CSE_SDK_DIR}/engine/DemoPlayerWrapper.cpp"
  "${CSE_SDK_DIR}/engine/DetailTexture.cpp"
  "${CSE_SDK_DIR}/engine/download.cpp"
  "${CSE_SDK_DIR}/engine/http_download_partial.cpp"
  "${CSE_SDK_DIR}/engine/http_download_partial.h"
  "${CSE_SDK_DIR}/engine/http_download_policy.cpp"
  "${CSE_SDK_DIR}/engine/http_download_policy.h"
  "${CSE_SDK_DIR}/engine/http_download_steam.cpp"
  "${CSE_SDK_DIR}/engine/http_download_steam.h"
  "${CSE_SDK_DIR}/engine/eventapi.cpp"
  "${CSE_SDK_DIR}/engine/filesystem.cpp"
  "${CSE_SDK_DIR}/engine/filesystem_internal.cpp"
  "${CSE_SDK_DIR}/engine/glHud.cpp"
  "${CSE_SDK_DIR}/engine/gl_draw.cpp"
  "${CSE_SDK_DIR}/engine/gl_effect_state.cpp"
  "${CSE_SDK_DIR}/engine/texture_upload.h"
  "${CSE_SDK_DIR}/engine/gl_mesh.cpp"
  "${CSE_SDK_DIR}/engine/gl_model.cpp"
  "${CSE_SDK_DIR}/engine/gl_refrag.cpp"
  "${CSE_SDK_DIR}/engine/gl_rlight.cpp"
  "${CSE_SDK_DIR}/engine/gl_rmain.cpp"
  "${CSE_SDK_DIR}/engine/gl_rmisc.cpp"
  "${CSE_SDK_DIR}/engine/gl_rsurf.cpp"
  "${CSE_SDK_DIR}/engine/gl_screen.cpp"
  "${CSE_SDK_DIR}/engine/gl_vidnt.cpp"
  "${CSE_SDK_DIR}/engine/gl_warp.cpp"
  "${CSE_SDK_DIR}/engine/hashpak.cpp"
  "${CSE_SDK_DIR}/engine/headless.cpp"
  "${CSE_SDK_DIR}/engine/host.cpp"
  "${CSE_SDK_DIR}/engine/host_cmd.cpp"
  "${CSE_SDK_DIR}/engine/hud.cpp"
  "${CSE_SDK_DIR}/engine/hud_scale.cpp"
  "${CSE_SDK_DIR}/engine/info.cpp"
  "${CSE_SDK_DIR}/engine/interface.cpp"
  "${CSE_SDK_DIR}/engine/ipratelimit.cpp"
  "${CSE_SDK_DIR}/engine/ipratelimitWrapper.cpp"
  "${CSE_SDK_DIR}/engine/key_binding_commands.h"
  "${CSE_SDK_DIR}/engine/keys.cpp"
  "${CSE_SDK_DIR}/engine/KeyValues.cpp"
  "${CSE_SDK_DIR}/engine/LoadBlob.cpp"
  "${CSE_SDK_DIR}/engine/l_studio.cpp"
  "${CSE_SDK_DIR}/engine/brush_model_loading.h"
  "${CSE_SDK_DIR}/engine/model_loading.h"
  "${CSE_SDK_DIR}/engine/model_visibility.h"
  "${CSE_SDK_DIR}/engine/studio_sanitize.h"
  "${CSE_SDK_DIR}/engine/decal_lumps.h"
  "${CSE_SDK_DIR}/engine/download_name_folding.h"
  "${CSE_SDK_DIR}/engine/mathlib.cpp"
  "${CSE_SDK_DIR}/engine/mem.cpp"
  "${CSE_SDK_DIR}/engine/MemPool.cpp"
  "${CSE_SDK_DIR}/engine/module.cpp"
  "${CSE_SDK_DIR}/engine/net_api.cpp"
  "${CSE_SDK_DIR}/engine/net_chan.cpp"
  "${CSE_SDK_DIR}/engine/net_ws.cpp"
  "${CSE_SDK_DIR}/engine/network_worker.cpp"
  "${CSE_SDK_DIR}/engine/night_vision.cpp"
  "${CSE_SDK_DIR}/engine/night_vision_gl.cpp"
  "${CSE_SDK_DIR}/engine/pmove.cpp"
  "${CSE_SDK_DIR}/engine/pmovedbg.cpp"
  "${CSE_SDK_DIR}/engine/pmovetst.cpp"
  "${CSE_SDK_DIR}/engine/pr_cmds.cpp"
  "${CSE_SDK_DIR}/engine/pr_edict.cpp"
  "${CSE_SDK_DIR}/engine/qgl.cpp"
  "${CSE_SDK_DIR}/engine/render/native/legacy_state.cpp"
  "${CSE_SDK_DIR}/engine/render/native/legacy_commands.cpp"
  "${CSE_SDK_DIR}/engine/render/native/legacy_texture.cpp"
  "${CSE_SDK_DIR}/engine/render/native/frame_stream.cpp"
  "${CSE_SDK_DIR}/engine/render/native/legacy_dispatch.cpp"
  "${CSE_SDK_DIR}/engine/registry.cpp"
  "${CSE_SDK_DIR}/engine/r_efx.cpp"
  "${CSE_SDK_DIR}/engine/r_part.cpp"
  "${CSE_SDK_DIR}/engine/r_studio.cpp"
  "${CSE_SDK_DIR}/engine/r_trans.cpp"
  "${CSE_SDK_DIR}/engine/r_triangle.cpp"
  "${CSE_SDK_DIR}/engine/Sequence.cpp"
  "${CSE_SDK_DIR}/engine/snd_dma.cpp"
  "${CSE_SDK_DIR}/engine/snd_mem.cpp"
  "${CSE_SDK_DIR}/engine/snd_mix.cpp"
  "${CSE_SDK_DIR}/engine/snd_sdl.cpp"
  "${CSE_SDK_DIR}/engine/snd_win.cpp"
  "${CSE_SDK_DIR}/engine/steamid.cpp"
  "${CSE_SDK_DIR}/engine/cse_client_features.cpp"
  "${CSE_SDK_DIR}/engine/cse_client_messages.cpp"
  "${CSE_SDK_DIR}/engine/cse_feature_drawing.cpp"
  "${CSE_SDK_DIR}/engine/cse_server_policy.cpp"
  "${CSE_SDK_DIR}/engine/sv_enttools.cpp"
  "${CSE_SDK_DIR}/engine/sv_log.cpp"
  "${CSE_SDK_DIR}/engine/sv_main.cpp"
  "${CSE_SDK_DIR}/engine/sv_move.cpp"
  "${CSE_SDK_DIR}/engine/sv_phys.cpp"
  "${CSE_SDK_DIR}/engine/sv_pmove.cpp"
  "${CSE_SDK_DIR}/engine/sv_remoteaccess.cpp"
  "${CSE_SDK_DIR}/engine/sv_secure.cpp"
  "${CSE_SDK_DIR}/engine/sv_steam3.cpp"
  "${CSE_SDK_DIR}/engine/sv_upld.cpp"
  "${CSE_SDK_DIR}/engine/sv_user.cpp"
  "${CSE_SDK_DIR}/engine/SystemWrapper.cpp"
  "${CSE_SDK_DIR}/engine/sys_dll.cpp"
  "${CSE_SDK_DIR}/engine/sys_dll2.cpp"
  "${CSE_SDK_DIR}/engine/sys_engine.cpp"
  "${CSE_SDK_DIR}/engine/sys_getmodes.cpp"
  "${CSE_SDK_DIR}/engine/sys_sdlwind.cpp"
  "${CSE_SDK_DIR}/engine/textures.cpp"
  "${CSE_SDK_DIR}/engine/thread.cpp"
  "${CSE_SDK_DIR}/engine/tmessage.cpp"
  "${CSE_SDK_DIR}/engine/traceinit.cpp"
  "${CSE_SDK_DIR}/engine/unicode_strtools.cpp"
  "${CSE_SDK_DIR}/engine/utlbuffer.cpp"
  "${CSE_SDK_DIR}/engine/utlsymbol.cpp"
  "${CSE_SDK_DIR}/engine/vgui2/BaseUISurface.cpp"
  "${CSE_SDK_DIR}/engine/vgui2/BaseUISurface_Font.cpp"
  "${CSE_SDK_DIR}/engine/vgui2/BaseUI_Interface.cpp"
  "${CSE_SDK_DIR}/engine/vgui2/FontTextureCache.cpp"
  "${CSE_SDK_DIR}/engine/vgui2/text_draw.cpp"
  "${CSE_SDK_DIR}/engine/vgui2/VGuiAutomation.cpp"
  "${CSE_SDK_DIR}/engine/vgui_EngineSurface.cpp"
  "${CSE_SDK_DIR}/engine/vgui_EngineSurfaceHW.cpp"
  "${CSE_SDK_DIR}/engine/vgui_background_blur_gl.cpp"
  "${CSE_SDK_DIR}/engine/vgui_background_effects.cpp"
  "${CSE_SDK_DIR}/engine/vgui_window_shadow.cpp"
  "${CSE_SDK_DIR}/engine/vgui_int.cpp"
  "${CSE_SDK_DIR}/engine/vgui_intwrap.cpp"
  "${CSE_SDK_DIR}/engine/vgui_intwrap2.cpp"
  "${CSE_SDK_DIR}/engine/view.cpp"
  "${CSE_SDK_DIR}/engine/voice.cpp"
  "${CSE_SDK_DIR}/engine/voice_gain.cpp"
  "${CSE_SDK_DIR}/engine/voice_mixer_controls.cpp"
  "${CSE_SDK_DIR}/engine/voice_record_dsound.cpp"
  "${CSE_SDK_DIR}/engine/voice_record_wavein.cpp"
  "${CSE_SDK_DIR}/engine/voice_sound_engine_interface.cpp"
  "${CSE_SDK_DIR}/engine/voice_wavefile.cpp"
  "${CSE_SDK_DIR}/engine/wad.cpp"
  "${CSE_SDK_DIR}/engine/webm_video.cpp"
  "${CSE_SDK_DIR}/engine/world.cpp"
  "${CSE_SDK_DIR}/engine/yuv2rgb.cpp"
  "${CSE_SDK_DIR}/engine/zone.cpp"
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
  "${CSE_SDK_DIR}/vgui2/controls/Menu.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/MenuButton.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/MenuItem.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/MessageBox.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/Panel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/PanelListPanel.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/ProgressBar.cpp"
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
  "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/FontAmalgam.cpp"
  "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/FontManager.cpp"
  "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/linuxfont.cpp"
  "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/vgui_key_translation.cpp"
  "${CSE_SDK_DIR}/common/ObjectList.cpp"
  "${CSE_SDK_DIR}/common/TokenLine.cpp"
  "${CSE_SDK_DIR}/engine/common.cpp"
  "${CSE_SDK_DIR}/engine/controls.cpp"
  "${CSE_SDK_DIR}/vgui2/controls/controls.cpp"
  "${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp"
)
if(WIN32)
  target_sources(hw_engine PRIVATE
    "${CSE_SDK_DIR}/engine/engine.rc"
  )
endif()
if(APPLE)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/voice_mixer_controls.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/voice_mixer_controls_coreaudio.cpp")
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/vgui2/vgui_surfacelib/native/MacFontDiscovery.cpp")
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/native_runtime_bootstrap.cpp")
  set_property(SOURCE
    "${CSE_SDK_DIR}/engine/voice_mixer_controls_coreaudio.cpp"
    "${CSE_SDK_DIR}/engine/native_runtime_bootstrap.cpp"
    APPEND PROPERTY COMPILE_OPTIONS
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
  cse_link_native_font_services(hw_engine)
  cse_link_native_voice_mixer(hw_engine)
endif()
if(APPLE AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/headless_mac.mm")
  set_property(SOURCE "${CSE_SDK_DIR}/engine/headless_mac.mm" APPEND PROPERTY COMPILE_OPTIONS -fobjc-arc)
  target_link_libraries(hw_engine PRIVATE "-framework AppKit")
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/VGui1NativeRuntime.cpp")
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/VGui1NativeAtlas.cpp")
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/VGui1NativeFontSelection.cpp")
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/native_mouse_cocoa.cpp")
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/native_socket_lifetime.cpp")
  set_property(SOURCE
    "${CSE_SDK_DIR}/engine/VGui1NativeRuntime.cpp"
    "${CSE_SDK_DIR}/engine/VGui1NativeAtlas.cpp"
    APPEND PROPERTY COMPILE_OPTIONS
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
  set_property(SOURCE
    "${CSE_SDK_DIR}/engine/VGui1NativeFontSelection.cpp"
    "${CSE_SDK_DIR}/engine/native_mouse_cocoa.cpp"
    "${CSE_SDK_DIR}/engine/native_socket_lifetime.cpp"
    APPEND PROPERTY COMPILE_OPTIONS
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
if(WIN32 AND CMAKE_SIZEOF_VOID_P EQUAL 8)
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/native_mouse_windows.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/native_mouse_windows.cpp" APPEND PROPERTY COMPILE_OPTIONS
      /EHs-c-
      /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/engine/native_mouse_windows.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
if(NOT WIN32)
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/common/legacy_wide_format.cpp")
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
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/voice_record_sdl.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/voice_record_sdl.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/engine/voice_record_sdl.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  set_property(SOURCE "${CSE_SDK_DIR}/engine/voice_record_dsound.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/voice_record_wavein.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/voice_record_native.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/voice_record_native.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/engine/voice_record_native.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  set_property(SOURCE "${CSE_SDK_DIR}/engine/BaseSystemModule.cpp" PROPERTY HEADER_FILE_ONLY TRUE)
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/common/native/BaseSystemModule.cpp" APPEND PROPERTY COMPILE_OPTIONS /fp:precise)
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
      -fno-exceptions
      -frtti
      -funwind-tables)
  endif()
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/html/native/browser_controller.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/html/native/browser_controller.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/engine/html/native/browser_controller.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/html/native/process_channel.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/html/native/process_channel.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/engine/html/native/process_channel.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/html/native/controller_factory.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/html/native/controller_factory.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/engine/html/native/controller_factory.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/webm_pcm_allocation.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/webm_pcm_allocation.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/engine/webm_pcm_allocation.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/native_mouse_window.cpp")
  if(MSVC)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/native_mouse_window.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHs-c- /fp:precise)
  else()
    set_property(SOURCE "${CSE_SDK_DIR}/engine/native_mouse_window.cpp" APPEND PROPERTY COMPILE_OPTIONS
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
  cse_configure_native_browser(hw_engine)
endif()

if(APPLE)
  target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/common/mac_settings_store.cpp")
  target_link_libraries(hw_engine PRIVATE "-framework CoreFoundation")
endif()

# Optional native radar renderer service.
target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/radar_engine_api.cpp"
  "${CSE_SDK_DIR}/engine/radar_renderer_api.cpp")

target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/render/backend.cpp")
# The SDL_GPU renderer. CMakeLists.txt gives these C++ files their exception and floating-point policy.
set(cse_gpu_renderer_sources)
if(CSE_ENABLE_GPU_RENDERER)
  set(cse_gpu_renderer_sources
    "${CSE_SDK_DIR}/engine/render/native/ambient_occlusion_renderer.cpp"
    "${CSE_SDK_DIR}/engine/render/native/bloom_lamps.cpp"
    "${CSE_SDK_DIR}/engine/render/native/bloom_renderer.cpp"
    "${CSE_SDK_DIR}/engine/render/native/scene_draw.cpp"
    "${CSE_SDK_DIR}/engine/render/native/gpu_device.cpp"
    "${CSE_SDK_DIR}/engine/render/native/gpu_shader_catalog.cpp"
    "${CSE_SDK_DIR}/engine/render/native/gpu_blit.cpp"
    "${CSE_SDK_DIR}/engine/render/native/gpu_session.cpp"
    "${CSE_SDK_DIR}/engine/render/native/presentation_surface_sdl.cpp"
    "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu.cpp"
    "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu_front.cpp"
    "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu_resources.cpp"
    "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu_blur.cpp"
    "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu_nightvision.cpp"
    "${CSE_SDK_DIR}/engine/render/native/render_thread.cpp"
    "${CSE_SDK_DIR}/engine/render/native/soft_smoke_renderer.cpp"
    "${CSE_SDK_DIR}/engine/render/native/volumetric_fog_renderer.cpp"
    "${CSE_SDK_DIR}/engine/ambient_occlusion.cpp"
    "${CSE_SDK_DIR}/engine/bloom.cpp"
    "${CSE_SDK_DIR}/engine/bloom_map.cpp"
    "${CSE_SDK_DIR}/engine/bloom_view.cpp"
    "${CSE_SDK_DIR}/engine/bloom_world.cpp"
    "${CSE_SDK_DIR}/engine/effect_view.cpp"
    "${CSE_SDK_DIR}/engine/night_vision_gpu.cpp"
    "${CSE_SDK_DIR}/engine/smooth_light.cpp"
    "${CSE_SDK_DIR}/engine/smooth_light_border.cpp"
    "${CSE_SDK_DIR}/engine/smooth_light_page.cpp"
    "${CSE_SDK_DIR}/engine/soft_smoke.cpp"
    "${CSE_SDK_DIR}/engine/soft_smoke_shape.cpp"
    "${CSE_SDK_DIR}/engine/vgui_background_blur_gpu.cpp"
    "${CSE_SDK_DIR}/engine/volumetric_fog.cpp"
    "${CSE_SDK_DIR}/engine/volumetric_fog_bake.cpp"
    "${CSE_SDK_DIR}/engine/world_effect.cpp")
  if(APPLE)
    list(APPEND cse_gpu_renderer_sources "${CSE_SDK_DIR}/engine/render/native/memory_pressure_apple.cpp")
    target_sources(hw_engine PRIVATE "${CSE_SDK_DIR}/engine/render/native/metal_drawable.mm"
      "${CSE_SDK_DIR}/engine/render/native/presentation_surface_metal.mm")
  else()
    list(APPEND cse_gpu_renderer_sources "${CSE_SDK_DIR}/engine/render/native/memory_pressure_win32.cpp")
  endif()
  target_sources(hw_engine PRIVATE ${cse_gpu_renderer_sources})
endif()

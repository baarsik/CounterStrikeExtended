# The hardware engine alone owns Metal. Dedicated/HLTV and OFF builds require no Metal tooling.
if(APPLE)
  option(CSE_ENABLE_METAL "Build the native macOS Metal renderer (default backend)" ON)
else()
  option(CSE_ENABLE_METAL "Build the native macOS Metal renderer (default backend)" OFF)
  if(CSE_ENABLE_METAL)
    message(FATAL_ERROR "CSE_ENABLE_METAL requires macOS")
  endif()
endif()

# Authoritative CMake build definition; edit this file directly.
cse_add_runtime(hw_engine SHARED "hw")
include("${CMAKE_CURRENT_LIST_DIR}/Sources.cmake")
if(MSVC)
  target_compile_options(hw_engine PRIVATE
    "$<$<COMPILE_LANGUAGE:C,CXX>:/W4>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/WX>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Od>"
    "$<$<AND:$<CONFIG:Debug>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/O1>"
    "$<$<AND:$<CONFIG:Release>,$<COMPILE_LANGUAGE:C,CXX>>:/Gy>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>,$<COMPILE_LANGUAGE:C,CXX>>:/Zi>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/D_MBCS>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:/MP>")
  set_property(TARGET hw_engine PROPERTY CXX_STANDARD 17)
  target_compile_definitions(hw_engine PRIVATE
    WIN32
    CSE_ENGINE_WSOCK32=1
    HL25_HW_ENGINE
    _CRT_SECURE_NO_WARNINGS
    LINK_MPG123_DLL)
  target_include_directories(hw_engine PRIVATE "${CSE_SDK_DIR}/engine")
  cse_target_dependency_include(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include")
  cse_target_dependency_include(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include/webm")
  cse_target_dependency_include(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include")
  cse_target_dependency_include(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include/webm")
  target_include_directories(hw_engine PRIVATE
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/utils/vgui/include"
    "${CSE_SDK_DIR}/external/SDL3/include")
  set_property(TARGET hw_engine APPEND_STRING PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>DLL")
  target_link_options(hw_engine PRIVATE
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/DEBUG:FULL>"
    "$<$<CONFIG:Release>:/OPT:NOICF>"
    "$<$<CONFIG:Release>:/OPT:REF>"
    /WX
    "$<$<CONFIG:Debug>:/INCREMENTAL>"
    "$<$<CONFIG:Debug>:/MAP:${CMAKE_BINARY_DIR}/symbols/Debug/hw_engine.map>")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/bz2d.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/freetyped.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/libexpatdMD.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/libpng16d.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/zsd.lib")
  cse_link_steam(hw_engine Debug)
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/bz2.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/freetype.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/libexpatMD.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/libpng16.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/zs.lib")
  target_link_libraries(hw_engine PRIVATE opengl32.lib wsock32.lib winmm.lib dxguid.lib dsound.lib)
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/brotlidec.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/brotlicommon.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/vorbisfile.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/vorbis.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/ogg.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/webm.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/vpx.lib")
  cse_link_mpg123(hw_engine Debug)
  cse_link_sdl3(hw_engine Debug)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/utils/vgui/include"
    "${CSE_SDK_DIR}/engine")
  cse_source_dependency_include("${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp" Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include")
  cse_source_dependency_include("${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp" Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include/webm")
  cse_source_dependency_include("${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp" Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include")
  cse_source_dependency_include("${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp" Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include/webm")
  set_property(SOURCE "${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/utils/vgui/include"
    "${CSE_SDK_DIR}/external/SDL3/include")
  target_link_options(hw_engine PRIVATE
    "$<$<CONFIG:Release>:/INCREMENTAL:NO>"
    "$<$<AND:$<CONFIG:Release>,$<BOOL:${CSE_RELEASE_DIAGNOSTICS}>>:/MAP:${CMAKE_BINARY_DIR}/symbols/Release/hw_engine.map>")
  cse_link_steam(hw_engine Release)
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/brotlidec.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/brotlicommon.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/vorbisfile.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/vorbis.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/ogg.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/webm.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/vpx.lib")
  cse_link_mpg123(hw_engine Release)
  cse_link_sdl3(hw_engine Release)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/tmessage_localization.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
  set_property(SOURCE
    "${CSE_SDK_DIR}/common/steam_service.cpp"
    "${CSE_SDK_DIR}/engine/BaseSystemModule.cpp"
    "${CSE_SDK_DIR}/engine/bitmap_win.cpp"
    "${CSE_SDK_DIR}/engine/buildnum.cpp"
    "${CSE_SDK_DIR}/engine/cdll_exp.cpp"
    "${CSE_SDK_DIR}/engine/cdll_int.cpp"
    "${CSE_SDK_DIR}/engine/chase.cpp"
    "${CSE_SDK_DIR}/engine/CircularBuffer.cpp"
    "${CSE_SDK_DIR}/engine/cl_demo.cpp"
    "${CSE_SDK_DIR}/engine/cl_draw.cpp"
    "${CSE_SDK_DIR}/engine/cl_ents.cpp"
    "${CSE_SDK_DIR}/engine/cl_extrap.cpp"
    "${CSE_SDK_DIR}/engine/cl_main.cpp"
    "${CSE_SDK_DIR}/engine/cl_parse.cpp"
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
    "${CSE_SDK_DIR}/engine/eventapi.cpp"
    "${CSE_SDK_DIR}/engine/filesystem.cpp"
    "${CSE_SDK_DIR}/engine/filesystem_internal.cpp"
    "${CSE_SDK_DIR}/engine/glHud.cpp"
    "${CSE_SDK_DIR}/engine/gl_draw.cpp"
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
    "${CSE_SDK_DIR}/engine/host.cpp"
    "${CSE_SDK_DIR}/engine/host_cmd.cpp"
    "${CSE_SDK_DIR}/engine/hud.cpp"
    "${CSE_SDK_DIR}/engine/info.cpp"
    "${CSE_SDK_DIR}/engine/interface.cpp"
    "${CSE_SDK_DIR}/engine/ipratelimit.cpp"
    "${CSE_SDK_DIR}/engine/ipratelimitWrapper.cpp"
    "${CSE_SDK_DIR}/engine/keys.cpp"
    "${CSE_SDK_DIR}/engine/KeyValues.cpp"
    "${CSE_SDK_DIR}/engine/LoadBlob.cpp"
    "${CSE_SDK_DIR}/engine/l_studio.cpp"
    "${CSE_SDK_DIR}/engine/mathlib.cpp"
    "${CSE_SDK_DIR}/engine/mem.cpp"
    "${CSE_SDK_DIR}/engine/MemPool.cpp"
    "${CSE_SDK_DIR}/engine/module.cpp"
    "${CSE_SDK_DIR}/engine/net_api.cpp"
    "${CSE_SDK_DIR}/engine/net_chan.cpp"
    "${CSE_SDK_DIR}/engine/net_ws.cpp"
    "${CSE_SDK_DIR}/engine/pmove.cpp"
    "${CSE_SDK_DIR}/engine/pmovedbg.cpp"
    "${CSE_SDK_DIR}/engine/pmovetst.cpp"
    "${CSE_SDK_DIR}/engine/pr_cmds.cpp"
    "${CSE_SDK_DIR}/engine/pr_edict.cpp"
    "${CSE_SDK_DIR}/engine/qgl.cpp"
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
    "${CSE_SDK_DIR}/engine/controls.cpp"
    "${CSE_SDK_DIR}/vgui2/controls/controls.cpp"
    "${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /fp:precise)
  set_property(SOURCE
    "${CSE_SDK_DIR}/engine/cd.cpp"
    "${CSE_SDK_DIR}/engine/mpg123_decoder.cpp"
    "${CSE_SDK_DIR}/engine/mpg123_music.cpp"
    "${CSE_SDK_DIR}/engine/network_worker.cpp"
    "${CSE_SDK_DIR}/engine/render/native/legacy_state.cpp"
    "${CSE_SDK_DIR}/engine/render/native/legacy_commands.cpp"
    "${CSE_SDK_DIR}/engine/render/native/legacy_texture.cpp"
    "${CSE_SDK_DIR}/engine/render/native/frame_stream.cpp"
    "${CSE_SDK_DIR}/engine/render/native/legacy_dispatch.cpp"
    "${CSE_SDK_DIR}/common/TextEntryClipboard.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /EHsc /fp:precise)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/sys_dll2.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHa /fp:precise)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/common.cpp" APPEND PROPERTY COMPILE_OPTIONS /fp:strict)
else()
  target_compile_features(hw_engine PRIVATE cxx_std_17)
  target_compile_options(hw_engine PRIVATE "SHELL:-include \"${CSE_SDK_DIR}/public/cse_posix_crt.h\"")
  if(APPLE)
    target_compile_definitions(hw_engine PRIVATE OSX POSIX)
    target_link_options(hw_engine PRIVATE "-Wl,-no_deduplicate")
  endif()
  target_compile_options(hw_engine PRIVATE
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
    "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions>"
    "$<$<COMPILE_LANGUAGE:CXX>:-frtti>"
    "$<$<COMPILE_LANGUAGE:CXX>:-funwind-tables>")
  target_compile_definitions(hw_engine PRIVATE HL25_HW_ENGINE)
  target_include_directories(hw_engine PRIVATE "${CSE_SDK_DIR}/engine")
  cse_target_dependency_include(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include")
  cse_target_dependency_include(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include/webm")
  cse_target_dependency_include(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include")
  cse_target_dependency_include(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/include/webm")
  target_include_directories(hw_engine PRIVATE
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/utils/vgui/include"
    "${CSE_SDK_DIR}/external/SDL3/include")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/bz2d.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/freetyped.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/libexpatdMD.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/libpng16d.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/zsd.lib")
  cse_link_steam(hw_engine Debug)
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/bz2.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/freetype.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/libexpatMD.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/libpng16.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/zs.lib")
  target_link_libraries(hw_engine PRIVATE "-framework OpenGL")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/brotlidec.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/brotlicommon.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/vorbisfile.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/vorbis.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/ogg.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/webm.lib")
  cse_link_import(hw_engine Debug "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/debug/lib/vpx.lib")
  cse_link_mpg123(hw_engine Debug)
  cse_link_sdl3(hw_engine Debug)
  cse_link_steam(hw_engine Release)
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/brotlidec.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/brotlicommon.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/vorbisfile.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/vorbis.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/ogg.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/webm.lib")
  cse_link_import(hw_engine Release "${CSE_SDK_DIR}/external/installed/x86-windows-static-md/lib/vpx.lib")
  cse_link_mpg123(hw_engine Release)
  cse_link_sdl3(hw_engine Release)
  set_property(SOURCE
    "${CSE_SDK_DIR}/engine/cd.cpp"
    "${CSE_SDK_DIR}/engine/mpg123_decoder.cpp"
    "${CSE_SDK_DIR}/engine/mpg123_music.cpp"
    "${CSE_SDK_DIR}/engine/network_worker.cpp"
    "${CSE_SDK_DIR}/engine/render/native/legacy_state.cpp"
    "${CSE_SDK_DIR}/engine/render/native/legacy_commands.cpp"
    "${CSE_SDK_DIR}/engine/render/native/legacy_texture.cpp"
    "${CSE_SDK_DIR}/engine/render/native/frame_stream.cpp"
    "${CSE_SDK_DIR}/engine/render/native/legacy_dispatch.cpp"
    "${CSE_SDK_DIR}/engine/sys_dll2.cpp"
    "${CSE_SDK_DIR}/common/TextEntryClipboard.cpp"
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
  set_property(SOURCE "${CSE_SDK_DIR}/engine/common.cpp" APPEND PROPERTY COMPILE_OPTIONS
    "$<$<CONFIG:Debug>:-O0>"
    "$<$<CONFIG:Release>:-O2>"
    -Wall
    -Wextra
    -Werror=shorten-64-to-32
    -Werror=pointer-to-int-cast
    -ffp-model=strict
    -ffp-contract=off
    ${CSE_CLANG_NONFATAL_WARNINGS}
    -Werror
    -fno-exceptions
    -frtti
    -funwind-tables)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/VGUI_EngineSurfaceWrap.cpp" APPEND PROPERTY INCLUDE_DIRECTORIES
    "${CSE_SDK_DIR}/utils/vgui/include"
    "${CSE_SDK_DIR}/engine"
    "${CSE_SDK_DIR}/common"
    "${CSE_SDK_DIR}/cl_dll"
    "${CSE_SDK_DIR}/public"
    "${CSE_SDK_DIR}/pm_shared"
    "${CSE_SDK_DIR}/utils/vgui/include"
    "${CSE_SDK_DIR}/external/SDL3/include")
endif()
target_link_libraries(hw_engine PRIVATE vgui)
cse_runtime_directory(hw_engine "")

# Indexed studio topology allocations fall back to the retained immediate renderer.
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/r_studio.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE "${CSE_SDK_DIR}/engine/r_studio.cpp" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()

# Shared image codec uses the same CRT as this module.
cse_link_webp(hw_engine)
if(MSVC)
  set_property(SOURCE
    "${CSE_SDK_DIR}/common/image_codec.cpp"
    "${CSE_SDK_DIR}/engine/gl_screen.cpp"
    "${CSE_SDK_DIR}/engine/gl_vidnt.cpp"
    APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE
    "${CSE_SDK_DIR}/common/image_codec.cpp"
    "${CSE_SDK_DIR}/engine/gl_screen.cpp"
    "${CSE_SDK_DIR}/engine/gl_vidnt.cpp"
    APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
endif()

if(CSE_ENABLE_METAL)
  target_compile_definitions(hw_engine PRIVATE CSE_ENABLE_METAL=1)
  set_target_properties(hw_engine PROPERTIES OBJCXX_STANDARD 17 OBJCXX_STANDARD_REQUIRED YES)
  target_link_libraries(hw_engine PRIVATE "-framework AppKit" "-framework QuartzCore")
  # The drawable source keeps Metal drawables across threads under ARC ownership.
  set_property(SOURCE "${CSE_SDK_DIR}/engine/render/native/metal_drawable.mm" APPEND PROPERTY COMPILE_OPTIONS
    -fobjc-arc)
  # Engine configuration flags are owned here; Release intentionally does not define NDEBUG.
  set_property(SOURCE "${CSE_SDK_DIR}/engine/render/backend.cpp" APPEND PROPERTY COMPILE_DEFINITIONS
    "CSE_METAL_DEBUG_DEVICE=$<IF:$<CONFIG:Debug>,1,0>")
  include("${CMAKE_CURRENT_LIST_DIR}/MetalShaders.cmake")
  cse_add_metal_shaders(hw_engine)
endif()
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/engine/radar_renderer_api.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
else()
  set_property(SOURCE "${CSE_SDK_DIR}/engine/render/backend.cpp"
    "${CSE_SDK_DIR}/engine/radar_renderer_api.cpp" APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
  if(CSE_ENABLE_METAL)
    set_property(SOURCE "${CSE_SDK_DIR}/engine/render/native/metal_draw.cpp"
      "${CSE_SDK_DIR}/engine/render/native/metal_session.cpp"
      "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu.cpp"
      "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu_resources.cpp"
      "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu_blur.cpp"
      "${CSE_SDK_DIR}/engine/render/native/radar_renderer_gpu_nightvision.cpp"
      "${CSE_SDK_DIR}/engine/night_vision_metal.cpp"
      APPEND PROPERTY COMPILE_OPTIONS -fexceptions)
  endif()
endif()

# Server address SRV lookups use the platform DNS client.
if(MSVC)
  set_property(SOURCE "${CSE_SDK_DIR}/common/server_dns_srv.cpp" APPEND PROPERTY COMPILE_OPTIONS /EHsc)
endif()
if(WIN32)
  target_link_libraries(hw_engine PRIVATE dnsapi.lib)
else()
  target_link_libraries(hw_engine PRIVATE resolv)
endif()

# Keep last: launchers pin this image's signed bytes.
cse_macos_sign_pinned_image(hw_engine)
